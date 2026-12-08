#pragma once
#include "at1_backdrop_layout.hpp"
#include "at1_display_resources.hpp"
#include "ps2/ram_snapshot.hpp"
#include <span>
#include <memory>
#include <stdexcept>

namespace ps2::renderer::gpu::hw { struct CapturedSceneColor; }

namespace at1::display_resources {
// A menu fade can retain physical detail. Ordinary RGB24 publications use
// the exact 640x448 sample-zero grid of the guest capture instead.
enum class RasterGrid { physical, guest };
using RasterLease=std::shared_ptr<const ps2::renderer::gpu::hw::CapturedSceneColor>;

// A band draw samples a rectangle of the immutable captured color while
// retaining the original band geometry and material state.
struct CapturePixels;
class BackdropSnapshot;
struct RasterBand {
    RasterLease raster;
    unsigned top{},padding{};
    RasterGrid grid{RasterGrid::physical};
    std::shared_ptr<const CapturePixels> tiles{};
    std::shared_ptr<const BackdropSnapshot> pending{};
    explicit operator bool() const noexcept { return bool(raster) || bool(pending); }
    bool valid() const noexcept {
        return bool(raster)!=bool(pending) && top<backdrop::height && top%backdrop::band_height==0 &&
            (padding==0 || padding==backdrop::band_padding);
    }
    bool operator==(const RasterBand &) const = default;
};

// An IMAGE publication has its own place in source order, even if its next
// sprite yields or selects another descriptor. The descriptor exposes the
// logical image to all consumers, including checkpoint and palette readers.
struct BandImage {
    RasterBand band;
    unsigned width{};
    bool valid() const noexcept {
        return band.valid() && (band.tiles || band.pending) && band.grid==RasterGrid::guest &&
            (width==backdrop::band_view_width || (width==2048u && !band.padding));
    }
};

// A GPU receipt can travel with its mapped pixels. Consumers that only
// retain the raster never need to join that receipt.
struct CapturePixels {
    virtual ~CapturePixels()=default;
    virtual bool readable() const {return true;}
    virtual std::span<const std::uint8_t> read() const=0;
};
struct CapturedTiles {
    std::shared_ptr<const CapturePixels> storage;
    RasterLease raster;
    std::size_t offset{},length{};

    std::span<const std::uint8_t> rgb() const & {
        if(!storage)return {};
        const auto bytes=storage->read();
        if(offset>bytes.size() || length>bytes.size()-offset)return {};
        return bytes.subspan(offset,length);
    }
    std::span<const std::uint8_t> rgb() const && = delete;
};

// The guest receives exact RGB24 bytes, never a lease on the physical
// scene texture. The byte projection can survive the backdrop owner, a
// bank overwrite, or a delayed replay digest independently.
struct CapturedBytes {
    std::shared_ptr<const CapturePixels> storage;
    std::size_t offset{},length{};
    std::span<const std::uint8_t> rgb() const & {
        if(!storage)return {};
        const auto bytes=storage->read();
        if(offset>bytes.size() || length>bytes.size()-offset)return {};
        return bytes.subspan(offset,length);
    }
    std::span<const std::uint8_t> rgb() const && = delete;
};
struct CaptureByteReceipt : ps2::DeviceRamBytes {
    virtual ~CaptureByteReceipt()=default;
    virtual CapturedBytes await_bytes() const=0;
    virtual bool published() const noexcept {return true;}
    bool readable() const final {
        if(!published())return false;
        const auto value=await_bytes();
        return !value.storage || value.storage->readable();
    }
    void copy(std::size_t extent,std::size_t offset,std::span<std::uint8_t> out) const final {
        const auto value=await_bytes();
        const auto rgb=value.rgb();
        if(rgb.size()!=extent || offset>extent || out.size()>extent-offset)
            throw std::runtime_error("invalid projected capture bytes");
        std::copy_n(rgb.data()+offset,out.size(),out.data());
    }
};
struct ReadyCaptureBytes final : CaptureByteReceipt {
    explicit ReadyCaptureBytes(const CapturedTiles &value):value_{value.storage,value.offset,value.length} {}
    CapturedBytes await_bytes() const override {return value_;}
private:
    const CapturedBytes value_;
};

// A backdrop reader can retain physical raster provenance. It owns this
// separate interface; it cannot be accidentally installed into guest RAM.
struct CaptureReceipt {
    virtual ~CaptureReceipt()=default;
    virtual CapturedTiles await() const=0;
    virtual bool published() const noexcept {return true;}
    virtual std::shared_ptr<const CaptureByteReceipt> guest_bytes() const=0;
};
struct ReadyCapture final : CaptureReceipt {
    explicit ReadyCapture(CapturedTiles value):value_(std::move(value)),
        bytes_(std::make_shared<const ReadyCaptureBytes>(value_)) {}
    CapturedTiles await() const override {return value_;}
    std::shared_ptr<const CaptureByteReceipt> guest_bytes() const override {return bytes_;}
private:
    const CapturedTiles value_;
    const std::shared_ptr<const CaptureByteReceipt> bytes_;
};

// Consecutive tiles in the backdrop buffer's row-major tile order.
struct CaptureSpan {
    Lease resources;
    SurfaceId color;
    unsigned first_tile{},count{};
    bool retain_raster{};
    bool valid() const noexcept {
        return resources && resources->object && resources->epoch && resources->lifetime &&
            resources->spec==SurfaceSpec{backdrop::width,backdrop::height,ColorFormat::rgb8,DepthFormat::unsigned16} &&
            color && (color==resources->colors[0] || color==resources->colors[1]) &&
            first_tile<backdrop::tile_count && count && count<=backdrop::tile_count-first_tile;
    }
};
// Immutable once published: one ordered receipt per exact guest write. Never
// lends guest RAM to the render owner. Only that owner resolves the snapshot;
// it has already consumed each capture marker before reaching this snapshot.
class BackdropSnapshot {
    struct Part {
        unsigned count;
        std::shared_ptr<const CaptureReceipt> receipt;
    };
    mutable std::vector<Part> parts_;
    unsigned next_{};
    mutable bool resolved_{};
    mutable CapturedTiles shared_;
    mutable std::vector<std::uint8_t> mixed_;
    mutable std::shared_ptr<const std::vector<std::uint32_t>> words_;
    struct BandPixels {
        unsigned top,width,padding;
        std::vector<std::uint8_t> bytes;
    };
    mutable std::optional<BandPixels> band_pixels_;

    // An edited bank retains only its published guest interval. Compare it
    // against capture candidates on the render owner to recover HD sampling
    // after an equal-value CPU store or an exact copy into the old bank.
    mutable std::optional<ps2::OwnedRamSnapshot> guest_;
    std::size_t guest_offset_{};
    mutable std::array<std::shared_ptr<const BackdropSnapshot>,2> candidates_{};

    void resolve() const {
        if(resolved_)return;
        if(!complete())throw std::logic_error("incomplete backdrop publication");
        if(guest_) {
            const auto bytes=guest_->resolve();
            for(const auto &candidate:candidates_) {
                if(!candidate)continue;
                const auto &capture=candidate->shared();
                if(!capture.raster)continue;
                const auto rgb=capture.rgb();
                if(guest_offset_<=rgb.size() && bytes.size()<=rgb.size()-guest_offset_ &&
                   std::equal(bytes.begin(),bytes.end(),rgb.begin()+guest_offset_)) {
                    shared_=capture;
                    break;
                }
            }
            if(!shared_.raster)mixed_=std::move(*guest_).take();
            guest_.reset();
            candidates_={};
            resolved_=true;
            return;
        }
        const auto result=[](const Part &part) {
            if(!part.receipt->published())throw std::logic_error("backdrop overtook capture publication");
            auto value=part.receipt->await();
            if(value.length!=part.count*backdrop::tile_bytes || !value.storage)
                throw std::logic_error("invalid backdrop capture receipt");
            return value;
        };
        auto common=result(parts_.front());
        std::vector<std::uint8_t> bytes;
        const auto append_rgb=[&](const CapturedTiles &capture) {
            const auto rgb=capture.rgb();
            if(rgb.size()!=capture.length)throw std::logic_error("invalid backdrop capture bytes");
            if(bytes.empty())bytes.reserve(backdrop::rgb_bytes);
            bytes.insert(bytes.end(),rgb.begin(),rgb.end());
        };
        for(std::size_t n=1;n<parts_.size();++n) {
            const auto part=result(parts_[n]);
            if(bytes.empty() && common.raster && part.raster==common.raster && part.storage==common.storage &&
               part.offset==common.offset+common.length) {
                common.length+=part.length;
            } else {
                if(bytes.empty())append_rgb(common);
                append_rgb(part);
            }
        }
        // Only a complete, zero-offset capture backs absolute guest bands.
        if(bytes.empty() && common.raster && !common.offset && common.length==backdrop::rgb_bytes)
            shared_=std::move(common);
        else {
            if(bytes.empty())append_rgb(common);
            mixed_=std::move(bytes);
        }
        // The render owner now holds the final raster or copied bytes.
        // RAM observers independently own their receipts. Keep every part
        // intact on failure so the same publication can be retried.
        std::vector<Part>{}.swap(parts_);
        resolved_=true;
    }
public:
    BackdropSnapshot()=default;
    BackdropSnapshot(ps2::OwnedRamSnapshot guest,std::size_t first,
                     std::array<std::shared_ptr<const BackdropSnapshot>,2> candidates)
        :next_(backdrop::tile_count),guest_(std::move(guest)),guest_offset_(first),
         candidates_(std::move(candidates)) {}

    std::span<const std::uint8_t> pixels(std::size_t offset,std::size_t bytes) const {
        resolve();
        const std::span<const std::uint8_t> data=shared_.raster ? shared_.rgb() : mixed_;
        const auto first=shared_.raster ? 0 : guest_offset_;
        if(offset<first || offset-first>data.size() || bytes>data.size()-(offset-first))
            throw std::logic_error("invalid backdrop pixel range");
        return data.subspan(offset-first,bytes);
    }
    std::shared_ptr<const std::vector<std::uint32_t>> surface_words() const {
        if(!words_) {
            auto words=std::make_shared<std::vector<std::uint32_t>>(backdrop::width*backdrop::height);
            backdrop::decode_surface(pixels(0,backdrop::rgb_bytes).data(),words->data());
            words_=std::move(words);
        }
        return words_;
    }
    std::span<const std::uint8_t> linear_band(unsigned top,unsigned width,unsigned padding) const {
        if(!band_pixels_ || top!=band_pixels_->top || width!=band_pixels_->width || padding!=band_pixels_->padding) {
            const auto offset=std::size_t(top)*backdrop::width*backdrop::pixel_bytes;
            const auto rgb=pixels(offset,backdrop::band_height*backdrop::width*backdrop::pixel_bytes);
            band_pixels_={top,width,padding,backdrop::linear_image(rgb.data(),backdrop::band_height,width,padding)};
        }
        return band_pixels_->bytes;
    }
    bool append(unsigned first,unsigned count,std::shared_ptr<const CaptureReceipt> receipt) {
        if(first!=next_ || !count || count>backdrop::tile_count-next_ || !receipt)return false;
        parts_.push_back({count,std::move(receipt)});
        next_+=count;
        return true;
    }
    bool complete() const noexcept {return next_==backdrop::tile_count;}
    const CapturedTiles &shared() const {resolve();return shared_;}
    std::span<const std::uint8_t> mixed() const {resolve();return mixed_;}
};

}
