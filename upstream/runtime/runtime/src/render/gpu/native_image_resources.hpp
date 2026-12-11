#pragma once

// Source-owned images and immutable palette values. The transfer adapter
// resolves placement and aliases before publishing these resources: neither
// their identity nor their samples depend on an address in graphics memory.
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <bitset>
#include <compare>
#include <coroutine>
#include <exception>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ps2::renderer::gpu::hw::native_image {

struct SourceKey {
    std::uint64_t object{};
    std::uint32_t part{}, bank{};
    auto operator<=>(const SourceKey &) const = default;
};

struct Upload {
    std::uint32_t width{}, height{}, format{};
    bool operator==(const Upload &) const = default;
};
struct SavedImage {
    SourceKey source;
    Upload layout;
    std::vector<std::uint8_t> pixels;
};

inline unsigned bits_per_sample(std::uint32_t format) noexcept {
    switch (format) {
    case 0x00: case 0x30: return 32;
    case 0x01: case 0x31: return 24;
    case 0x02: case 0x0a: case 0x32: case 0x3a: return 16;
    case 0x13: case 0x1b: return 8;
    case 0x14: case 0x24: case 0x2c: return 4;
    default: return 0;
    }
}

// Sample values are linear, row-major and unexpanded. An indexed image owns
// indices independently of the palette selected by any particular material.
// IDs identify a source lifetime; revisions identify immutable contents.
struct ImagePixels {
    std::uint64_t revision{};
    std::vector<std::uint32_t> samples;
    // Native 32-bit images borrow aligned words. Other formats keep their
    // original packed texels until a material requests decoded colors.
    std::vector<std::uint8_t> packed{};
};
template<unsigned Bytes>
inline std::uint32_t read_texel(const std::uint8_t *data) noexcept {
    std::uint32_t value=0;
    for (unsigned byte=0;byte<Bytes;++byte) value|=std::uint32_t(data[byte])<<(8*byte);
    return value;
}

struct Image {
    std::uint64_t id{}, revision{};
    std::uint32_t width{}, height{}, format{};
    std::shared_ptr<const ImagePixels> pixels;
    // Logical aliases keep the first active publication of these pixels alive.
    std::shared_ptr<const Image> pixel_source{};
    bool raw_rgba() const noexcept { return format == 0 || format == 0x30; }
    bool word_backed() const noexcept { return std::endian::native == std::endian::little && raw_rgba(); }
    bool complete() const noexcept {
        if (!pixels) return false;
        const auto count=std::uint64_t(width)*height;
        if (word_backed()) return pixels->samples.size()==count;
        const auto bits=bits_per_sample(format);
        if (!bits || count>UINT64_MAX/4) return false;
        return pixels->packed.size()==(count/8)*bits+((count%8)*bits+7)/8;
    }
    std::uint32_t sample(std::size_t i) const noexcept {
        if (word_backed()) return pixels->samples[i];
        const auto *data=pixels->packed.data();
        switch (bits_per_sample(format)) {
        case 32: return read_texel<4>(data+4*i);
        case 24: return read_texel<3>(data+3*i);
        case 16: return read_texel<2>(data+2*i);
        case 8: return data[i];
        default: return (data[i/2]>>(4*(i%2)))&15u;
        }
    }
    std::span<const std::uint8_t> source_bytes() const noexcept {
        if (!pixels)return {};
        if (word_backed())
            return {reinterpret_cast<const std::uint8_t *>(pixels->samples.data()),pixels->samples.size()*sizeof(std::uint32_t)};
        return pixels->packed;
    }
};

// A suspended source upload owns its staging state. Only its ordered caller
// advances it. Retained visual samples may read the registry between steps.
class Publication {
public:
    struct promise_type {
        std::shared_ptr<const Image> result;
        std::exception_ptr error;
        Publication get_return_object() noexcept {
            return Publication(std::coroutine_handle<promise_type>::from_promise(*this));
        }
        std::suspend_always initial_suspend() noexcept {return {};}
        std::suspend_always final_suspend() noexcept {return {};}
        void return_value(std::shared_ptr<const Image> image) noexcept {result=std::move(image);}
        void unhandled_exception() noexcept {error=std::current_exception();}
    };

private:
    using Handle=std::coroutine_handle<promise_type>;
    Handle handle_{};
    explicit Publication(Handle handle) noexcept :handle_(handle) {}

public:
    Publication()=default;
    Publication(Publication &&other) noexcept :handle_(std::exchange(other.handle_,{})) {}
    Publication &operator=(Publication &&other) noexcept {
        if(handle_)handle_.destroy();
        handle_=std::exchange(other.handle_,{});
        return *this;
    }
    ~Publication() {if(handle_)handle_.destroy();}
    explicit operator bool() const noexcept {return bool(handle_);}
    bool advance() {
        handle_.resume();
        if(handle_.promise().error)std::rethrow_exception(handle_.promise().error);
        return handle_.done();
    }
    const auto &result() const noexcept {return handle_.promise().result;}
};

// Images and CLUTs can outlive their source registry. Reserve disjoint
// revision ranges so individual publications need no synchronization.
inline std::uint64_t publication_revision() {
    constexpr std::uint64_t block=1u<<16;
    static thread_local std::uint64_t next{};
    if(!(next&(block-1))) {
        static std::atomic_uint64_t ranges{1};
        const auto index=ranges.fetch_add(1,std::memory_order_relaxed);
        if(index>UINT64_MAX/block)throw std::overflow_error("Native image revisions exhausted");
        next=index*block;
    }
    return next++;
}

struct Palette {
    std::uint64_t id{};
    const std::uint64_t revision=publication_revision();
    Palette()=default;
    // A copy may be edited before publication. It cannot inherit the original
    // immutable identity or a link to the original interned colors.
    Palette(const Palette &other):id(other.id),entries(other.entries),valid(other.valid) {}
    std::array<std::uint32_t, 512> entries{};
    std::bitset<512> valid;
    // A decoded texture can retain interned colors without retaining the
    // source publication that selected them. Direct caller values need no interning.
    std::weak_ptr<const Palette> contents{};
};

// A patch is expressed in source-image coordinates. Linear rows also cover
// CSM2 after its source origin has been resolved at the transfer boundary.
enum class PaletteOrder { linear, csm1_4, csm1_8 };
struct PalettePatch {
    std::uint32_t first{}, count{}, source_x{}, source_y{};
    PaletteOrder order{PaletteOrder::linear};
    bool operator==(const PalettePatch &) const =default;
};

inline bool palette_format(std::uint32_t format) noexcept {
    return format == 0 || format == 1 || format == 2 || format == 0x0a;
}

// A binding can observe the current publication without retaining a source
// address or polling the complete registry. Only the registry owns the token;
// an old Image lease cannot keep a replaced/retired publication current.
class SourceReceipt {
    std::weak_ptr<const char> publication_;
    explicit SourceReceipt(const std::shared_ptr<const char> &publication) : publication_(publication) {}
    friend class Registry;
public:
    SourceReceipt()=default;
    bool current() const noexcept { return !publication_.expired(); }
};

// A single ordered source owner publishes resources. Only the immutable
// leases cross to render, interpolation and already recorded consumers.
class Registry {
    struct PublishedImage {
        std::shared_ptr<const Image> image;
        // Most uploads are never observed by a retained view. Allocate a
        // revocation token only on its first actual binding.
        std::shared_ptr<const char> receipt;
    };
    std::map<SourceKey, PublishedImage> images_;
    struct InternedPalette {
        std::weak_ptr<const Palette> contents;
        std::weak_ptr<const Palette> publication;
        std::shared_ptr<const Palette> publish(const std::shared_ptr<const Palette> &value) {
            if (auto current=publication.lock()) return current;
            // Alias the same immutable colors through one lifetime shared by
            // all their active CPU users, independently of decoded residency.
            auto owner=std::make_shared<std::shared_ptr<const Palette>>(value);
            std::shared_ptr<const Palette> current(owner,value.get());
            publication=current;
            return current;
        }
    };
    std::unordered_map<std::size_t,std::vector<InternedPalette>> palettes_;
    std::uint64_t next_id_{1};
    std::uint64_t image_generation_{1};
    unsigned palette_insertions_{};

    // Transfers can retire a source and immediately republish its pixels
    // under a different object. Keep a bounded history of proven values
    // independently of logical source lifetimes and decoded GPU residency.
    struct HistoricalPixels {
        Image content;
        std::weak_ptr<const Image> published;
    };
    using PixelHistory=std::multimap<std::size_t,HistoricalPixels>;
    PixelHistory pixel_history_;
    std::deque<PixelHistory::iterator> pixel_order_;
    std::size_t pixel_bytes_{};
    static constexpr std::size_t pixel_budget=16u<<20;
    static std::size_t pixel_charge(const ImagePixels &pixels) {
        return pixels.samples.capacity()*sizeof(std::uint32_t)+pixels.packed.capacity();
    }
    void remember_pixels(std::size_t hash,const std::shared_ptr<const Image> &image) {
        const auto bytes=pixel_charge(*image->pixels);
        if (bytes>pixel_budget)return;
        while (pixel_bytes_+bytes>pixel_budget || pixel_order_.size()>=1024) {
            const auto oldest=pixel_order_.front();
            pixel_bytes_-=pixel_charge(*oldest->second.content.pixels);
            pixel_history_.erase(oldest);
            pixel_order_.pop_front();
        }
        pixel_order_.emplace_back();
        try { pixel_order_.back()=pixel_history_.emplace(hash,HistoricalPixels{*image,image}); }
        catch (...) { pixel_order_.pop_back(); throw; }
        pixel_bytes_+=bytes;
    }

    static std::uint64_t take(std::uint64_t &next) {
        if (!next) throw std::overflow_error("Native image identity exhausted");
        return next++;
    }
    void change_images() {
        if (image_generation_==UINT64_MAX) throw std::overflow_error("Native image generation exhausted");
        ++image_generation_;
    }
    static constexpr std::size_t block_bytes=64u<<10;
    enum class Match { different, equal, partial };
    static Match compare(const Image &image,Upload layout,std::span<const std::uint8_t> bytes,
                         bool odd_nibble,std::size_t &offset) {
        const auto stored=image.source_bytes();
        if(image.width!=layout.width || image.height!=layout.height || image.format!=layout.format ||
           stored.size()!=bytes.size())return Match::different;
        const auto whole=bytes.size()-unsigned(odd_nibble);
        const auto count=std::min(block_bytes,whole-offset);
        if(count && std::memcmp(stored.data()+offset,bytes.data()+offset,count))return Match::different;
        offset+=count;
        if(offset<whole)return Match::partial;
        return !odd_nibble || stored.back()==(bytes.back()&15u) ? Match::equal : Match::different;
    }
    void prune_palettes() {
        for (auto it = palettes_.begin(); it != palettes_.end();) {
            std::erase_if(it->second, [](const auto &entry) { return entry.contents.expired(); });
            if (it->second.empty()) it = palettes_.erase(it);
            else ++it;
        }
    }

    template<class BeforeChange>
    void invalidate(SourceKey key,BeforeChange before_change) {
        const auto found=images_.find(key);
        if (found==images_.end()) return;
        before_change();
        change_images();
        images_.erase(found);
    }

public:
    Registry() = default;
    Registry(const Registry &) = delete;
    Registry &operator=(const Registry &) = delete;
    std::uint64_t image_generation() const noexcept {return image_generation_;}
    std::shared_ptr<const Image> find(SourceKey key) const {
        const auto found = images_.find(key);
        return found == images_.end() ? nullptr : found->second.image;
    }
    struct Observation {
        std::shared_ptr<const Image> image;
        SourceReceipt receipt;
    };
    Observation observe(SourceKey key) {
        const auto found=images_.find(key);
        if(found==images_.end())return {};
        auto &value=found->second;
        if(!value.receipt)value.receipt=std::make_shared<const char>(0);
        return {value.image,SourceReceipt{value.receipt}};
    }
    void release(SourceKey key) { invalidate(key,[] {}); }
    bool release_object(std::uint64_t object) {return release_object_ordered(object,[] {});}
    template<class BeforeChange> bool release_object_ordered(std::uint64_t object, BeforeChange before_change) {
        const auto first=object ? images_.lower_bound({object,0,0}) : images_.begin();
        if(first==images_.end() || (object && first->first.object!=object))return false;
        const auto last=object ? images_.upper_bound({object,UINT32_MAX,UINT32_MAX}) : images_.end();
        before_change();
        change_images();
        images_.erase(first,last);
        return true;
    }
    template<class Predicate> bool release_if(Predicate matches) {
        return release_if_ordered(matches,[] {});
    }
    template<class Predicate,class BeforeChange>
    bool release_if_ordered(Predicate matches, BeforeChange before_change) {
        bool changed=false;
        for(auto it=images_.begin();it!=images_.end();) {
            if(!matches(it->first)) {++it;continue;}
            if(!changed) {before_change();change_images();changed=true;}
            it=images_.erase(it);
        }
        return changed;
    }
    std::vector<SavedImage> snapshot() const {
        std::vector<SavedImage> result;result.reserve(images_.size());
        for(const auto &[key,published]:images_) {
            const auto &image=published.image;
            const auto bytes=image->source_bytes();
            result.push_back({key,{image->width,image->height,image->format},{bytes.begin(),bytes.end()}});
        }
        return result;
    }
    void restore(std::span<const SavedImage> saved) {
        clear();
        for(const auto &image:saved)
            if(!upload(image.source,image.layout,image.pixels))
                throw std::invalid_argument("invalid saved native image");
    }
    void clear() {
        if (!images_.empty()) change_images();
        images_.clear(); palettes_.clear(); palette_insertions_ = 0;
        pixel_order_.clear(); pixel_history_.clear(); pixel_bytes_=0;
        // Retained consumers can outlive a reset; never reuse their IDs.
    }

    std::shared_ptr<const Image> upload(SourceKey key, Upload upload, std::span<const std::uint8_t> bytes,
                                        std::vector<std::uint32_t> *owned_words=nullptr) {
        return upload_ordered(key,upload,bytes,[] {},owned_words);
    }

    // Recorded draws must keep the previous revision. A byte-identical
    // publication needs no ordering barrier because it creates no new value.
    template<class BeforeChange>
    std::shared_ptr<const Image> upload_ordered(SourceKey key, Upload upload,
                                               std::span<const std::uint8_t> bytes, BeforeChange before_change,
                                               std::vector<std::uint32_t> *owned_words=nullptr) {
        auto publication=begin_upload(key,upload,bytes,std::move(before_change),owned_words);
        while(!publication.advance()) {}
        return publication.result();
    }

    // The caller retains the immutable input and the FIFO head until completion.
    // Each pass compares, hashes, copies or expands at most one block before yielding.
    template<class BeforeChange>
    Publication begin_upload(SourceKey key,Upload upload,std::span<const std::uint8_t> bytes,
                             BeforeChange before_change,std::vector<std::uint32_t> *owned_words=nullptr,
                             std::vector<std::uint8_t> *owned_bytes=nullptr) {
        const auto bits=bits_per_sample(upload.format);
        const auto count=std::uint64_t(upload.width)*upload.height;
        constexpr auto max_samples=std::numeric_limits<std::ptrdiff_t>::max()/sizeof(std::uint32_t);
        if(!bits || !count || count>max_samples) {invalidate(key,before_change);co_return nullptr;}
        const auto meaningful=(count/8u)*bits+((count%8u)*bits+7u)/8u;
        if(meaningful>bytes.size()) {invalidate(key,before_change);co_return nullptr;}
        bytes=bytes.first(static_cast<std::size_t>(meaningful));
        const bool odd_nibble=bits==4 && (count&1u);
        const auto previous=find(key);
        if(previous) {
            std::size_t at=0;
            auto match=compare(*previous,upload,bytes,odd_nibble,at);
            while(match==Match::partial) {
                co_await std::suspend_always{};
                match=compare(*previous,upload,bytes,odd_nibble,at);
            }
            if(match==Match::equal)co_return previous;
        }

        before_change();
        auto value=std::make_shared<Image>();
        value->width=upload.width;value->height=upload.height;value->format=upload.format;
        value->id=previous ? previous->id : take(next_id_);
        value->revision=publication_revision();
        std::size_t hash=0;
        const auto whole=bytes.size()-unsigned(odd_nibble);
        for(std::size_t at=0;at<whole;) {
            const auto length=std::min(block_bytes,whole-at);
            const auto block=std::string_view(reinterpret_cast<const char *>(bytes.data()+at),length);
            hash^=std::hash<std::string_view>{}(block)+0x9e3779b9u+(hash<<6)+(hash>>2);
            at+=length;
            if(at<whole)co_await std::suspend_always{};
        }
        if(odd_nibble)hash^=bytes.back()&15u;
        const auto [first,last]=pixel_history_.equal_range(hash);
        for(auto it=first;it!=last;++it) {
            std::size_t at=0;
            auto match=compare(it->second.content,upload,bytes,odd_nibble,at);
            while(match==Match::partial) {
                co_await std::suspend_always{};
                match=compare(it->second.content,upload,bytes,odd_nibble,at);
            }
            if(match==Match::equal) {
                auto &entry=it->second;
                value->pixels=entry.content.pixels;
                value->pixel_source=entry.published.lock();
                if(!value->pixel_source)entry.published=value;
                break;
            }
        }
        if(!value->pixels) {
            auto pixels=std::make_shared<ImagePixels>();
            pixels->revision=value->revision;
            if(value->word_backed() && owned_words && owned_words->size()==count &&
               bytes.data()==reinterpret_cast<const std::uint8_t *>(owned_words->data())) {
                pixels->samples=std::move(*owned_words);
            } else if (value->word_backed()) {
                pixels->samples.reserve(count);
                for(std::size_t at=0;at<count;) {
                    const auto end=std::min<std::size_t>(count,at+block_bytes/4);
                    pixels->samples.resize(end);
                    std::memcpy(pixels->samples.data()+at,bytes.data()+4*at,(end-at)*4);
                    at=end;
                    if(at<count)co_await std::suspend_always{};
                }
            } else {
                if (owned_bytes && bytes.data()==owned_bytes->data() && bytes.size()==owned_bytes->size()) {
                    pixels->packed=std::move(*owned_bytes);
                } else {
                    pixels->packed.reserve(bytes.size());
                    for(std::size_t at=0;at<bytes.size();) {
                        const auto end=std::min(bytes.size(),at+block_bytes);
                        pixels->packed.insert(pixels->packed.end(),bytes.begin()+at,bytes.begin()+end);
                        at=end;
                        if(at<bytes.size())co_await std::suspend_always{};
                    }
                }
                if(odd_nibble)pixels->packed.back()&=15u;
            }
            value->pixels=std::move(pixels);
            remember_pixels(hash,value);
        }
        change_images();
        images_.insert_or_assign(key,PublishedImage{value,{}});
        co_return value;
    }

    std::shared_ptr<const Palette> intern_palette(const std::array<std::uint32_t, 512> &entries,
                                                const std::bitset<512> &valid) {
        // Undefined entries are not observable contents. A later partial
        // patch carries their invalidity, never an arbitrary previous value.
        auto canonical = entries;
        std::size_t hash = std::hash<std::bitset<512>>{}(valid);
        for (std::size_t i = 0; i < canonical.size(); ++i) {
            if (!valid[i]) canonical[i] = 0;
            hash ^= std::size_t(canonical[i]) + std::size_t(0x9e3779b9u) + (hash << 6) + (hash >> 2);
        }
        if (auto found = palettes_.find(hash); found != palettes_.end()) {
            for (auto it = found->second.begin(); it != found->second.end();) {
                if (auto value = it->contents.lock()) {
                    if (value->valid == valid && value->entries == canonical) return it->publish(value);
                    ++it;
                } else it = found->second.erase(it);
            }
        }
        // Bound dead interning entries even when an animated palette never
        // repeats. Live immutable palettes remain owned by their consumers.
        if (++palette_insertions_ == 64) { prune_palettes(); palette_insertions_ = 0; }
        auto value = std::make_shared<Palette>();
        value->entries = std::move(canonical); value->valid = valid;
        value->id = take(next_id_);
        value->contents=value;
        auto &entry=palettes_[hash].emplace_back(InternedPalette{value,{}});
        return entry.publish(value);
    }

    std::shared_ptr<const Palette> load_palette(const std::shared_ptr<const Palette> &parent,
                                              const Image &source, PalettePatch patch) {
        if (!source.pixels || !palette_format(source.format) || !source.width || !source.height || !source.complete() ||
            patch.first >= 512 || !patch.count || patch.count > 512 ||
            (patch.order == PaletteOrder::csm1_4 && patch.count != 16) ||
            (patch.order == PaletteOrder::csm1_8 && patch.count != 256) ||
            (patch.order != PaletteOrder::linear && patch.order != PaletteOrder::csm1_4 && patch.order != PaletteOrder::csm1_8))
            return {};
        std::array<std::uint32_t, 512> entries{};
        std::bitset<512> valid;
        if (parent) { entries = parent->entries; valid = parent->valid; }
        for (unsigned k = 0; k < patch.count; ++k) {
            std::uint64_t x = patch.source_x, y = patch.source_y;
            if (patch.order == PaletteOrder::linear) x += k;
            else if (patch.order == PaletteOrder::csm1_4) { x += k & 7u; y += k >> 3u; }
            else {
                const auto j = (k & ~0x18u) | ((k & 8u) << 1u) | ((k & 16u) >> 1u);
                x += j & 15u; y += j >> 4u;
            }
            if (x >= source.width || y >= source.height) return {};
            const auto destination = (patch.first + k) & 511u;
            entries[destination] = source.sample(static_cast<std::size_t>(y * source.width + x));
            valid.set(destination);
        }
        return intern_palette(entries, valid);
    }
};

// Return the exact, fully covered top-left image extent. Texture wrapping,
// mip selection, aliases and placement have already been resolved by the
// material owner. TEXA uses its original register layout, not packed TA0/TA1.
inline std::optional<std::vector<std::uint32_t>> decode(const Image &image, const Palette *palette,
        std::uint64_t texa, bool aem, std::uint32_t width, std::uint32_t height,
        std::uint32_t palette_storage_format = 0, std::uint32_t palette_first = 0) {
    if (!image.pixels || !width || !height || width > image.width || height > image.height || !bits_per_sample(image.format) ||
        !image.complete()) return {};
    if (image.word_backed()) {
        const auto samples=std::span(image.pixels->samples);
        const auto count=std::size_t(width)*height;
        if (width==image.width) return std::vector<std::uint32_t>(samples.begin(),samples.begin()+count);
        std::vector<std::uint32_t> cropped;
        cropped.reserve(count);
        for (unsigned y=0; y<height; ++y) {
            const auto row=samples.subspan(std::size_t(y)*image.width,width);
            cropped.insert(cropped.end(),row.begin(),row.end());
        }
        return cropped;
    }
    const auto psm = image.format;
    const bool four = psm == 0x14 || psm == 0x24 || psm == 0x2c;
    const bool indexed = four || psm == 0x13 || psm == 0x1b;
    if (indexed && (!palette || !palette_format(palette_storage_format) ||
                    palette_first > 512u - (four ? 16u : 256u))) return {};
    const auto alpha0 = std::uint32_t(texa) & 255u;
    const auto alpha1 = std::uint32_t(texa >> 32) & 255u;
    const auto expand16 = [alpha0,alpha1,aem](std::uint32_t value) {
        const auto alpha = (value & 0x8000u) ? alpha1 : aem && !(value & 0x7fffu) ? 0u : alpha0;
        return ((value & 31u) << 3u) | (((value >> 5u) & 31u) << 11u) |
            (((value >> 10u) & 31u) << 19u) | (alpha << 24u);
    };
    std::vector<std::uint32_t> result(std::size_t(width) * height);
    const unsigned colors = four ? 16u : 256u;
    if (indexed && result.size() > colors) {
        // Prove coverage once for this bank, not once for every texel. Keep
        // the checked path for tiny crops and for sparse CLUTs: an unused
        // invalid entry must not reject an otherwise valid crop.
        unsigned known = 0;
        while (known < colors && palette->valid[palette_first + known]) ++known;
        if (known == colors) {
            const auto *lookup = palette->entries.data() + palette_first;
            std::array<std::uint32_t, 256> rgba;
            if (palette_storage_format == 2 || palette_storage_format == 0x0a) {
                std::transform(lookup, lookup + colors, rgba.begin(), expand16);
                lookup = rgba.data();
            }
            for (unsigned y = 0; y < height; ++y) {
                const auto row = std::size_t(y)*image.width;
                auto out = result.data()+std::size_t(y)*width;
                if (!four) {
                    const auto *indices=image.pixels->packed.data()+row;
                    std::transform(indices,indices+width,out,[&](auto i) {return lookup[i];});
                } else {
                    const auto *indices=image.pixels->packed.data()+row/2;
                    unsigned x=0;
                    if (row & 1) out[x++]=lookup[*indices++ >> 4];
                    for (; width-x>=2; x+=2) {
                        const auto pair=*indices++;
                        out[x]=lookup[pair & 15u];
                        out[x+1]=lookup[pair >> 4];
                    }
                    if (x<width) out[x]=lookup[*indices & 15u];
                }
            }
            return result;
        }
    }
    if (indexed) {
        for (unsigned y=0; y<height; ++y) for (unsigned x=0; x<width; ++x) {
            const auto index=image.sample(std::size_t(y)*image.width+x);
            const auto entry=palette_first+index;
            if (!palette->valid[entry]) return {};
            const auto color=palette->entries[entry];
            result[std::size_t(y)*width+x]=(palette_storage_format==2 || palette_storage_format==0x0a) ? expand16(color) : color;
        }
        return result;
    }
    const auto convert=[&]<unsigned Bytes>(auto unpack) {
        for (unsigned y=0;y<height;++y) {
            const auto *src=image.pixels->packed.data()+std::size_t(y)*image.width*Bytes;
            auto *dst=result.data()+std::size_t(y)*width;
            for (unsigned x=0;x<width;++x) dst[x]=unpack(read_texel<Bytes>(src+x*Bytes));
        }
    };
    switch (bits_per_sample(psm)) {
    case 16: convert.template operator()<2>(expand16); break;
    case 24: convert.template operator()<3>([=](auto value) {
        return value|((aem && !value ? 0u : alpha0)<<24u);
    }); break;
    case 32: convert.template operator()<4>(std::identity{}); break;
    }
    return result;
}

} // namespace ps2::renderer::gpu::hw::native_image
