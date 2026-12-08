#pragma once
#include "at1_backdrop_layout.hpp"
#include "at1_display_resources.hpp"
#include <span>
#include <memory>

namespace ps2::renderer::gpu::hw { struct CapturedSceneColor; }

namespace at1::display_resources {
// A menu fade can retain physical detail. Ordinary RGB24 publications use
// the exact 640x448 sample-zero grid of the guest capture instead.
enum class RasterGrid { physical, guest };
using RasterLease=std::shared_ptr<const ps2::renderer::gpu::hw::CapturedSceneColor>;

// A band draw samples a rectangle of the immutable captured color while
// retaining the original band geometry and material state.
struct CapturePixels;
struct RasterBand {
    RasterLease raster;
    unsigned top{},padding{};
    RasterGrid grid{RasterGrid::physical};
    std::shared_ptr<const CapturePixels> tiles{};
    explicit operator bool() const noexcept { return bool(raster); }
    bool valid() const noexcept {
        return raster && top<backdrop::height && top%backdrop::band_height==0 &&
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
        return band.valid() && band.tiles && band.grid==RasterGrid::guest &&
            (width==backdrop::band_view_width || (width==2048u && !band.padding));
    }
};

// A GPU receipt can travel with its mapped pixels. Consumers that only
// retain the raster never need to join that receipt.
struct CapturePixels {
    virtual ~CapturePixels()=default;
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

// Publication owns a source-ordered receipt; observing pixels is separate
// from issuing it. A renderer may complete the receipt before the GPU fence.
struct CaptureReceipt {
    virtual ~CaptureReceipt()=default;
    virtual CapturedTiles await() const=0;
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
}
