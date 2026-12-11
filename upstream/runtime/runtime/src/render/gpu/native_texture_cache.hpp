#pragma once
// Immutable source images own their decoded texture storage. No source address,
// packed memory, page revision or GPU palette slot enters this cache.
#include <at1/vulkan.h>
#include <at1/vulkan_upload_stream.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>
#include "at1_hd_textures.hpp"
#include "at1_dds.hpp"
#include "native_image_binding.hpp"
#include "native_pc_material.hpp"
#include "native_rgb_binding.hpp"
#include "qmap_alpha_support.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/at1_tail_trace.hpp"

namespace ps2::renderer::gpu::hw {

using native_image::source_texture_extent;

inline bool replacement_requires_exact_alpha(const std::uint32_t *setup) {
    const auto raster=pc_material::decode(setup);
    constexpr unsigned alpha_blend=8u,pabe=1024u;
    const bool per_pixel_blend=(raster.flags&(pabe|alpha_blend))==(pabe|alpha_blend);
    return raster.texture_opacity!=pc_material::TextureOpacity::vertex &&
        (raster.tests_opacity() || per_pixel_blend);
}

// The atlas coverage proof needs bounds from the uploaded texels after CLUT,
// TA and AEM conversion. Small tile bounds keep that metadata with the sealed
// texture revision without retaining a second copy of its pixels.
class AtlasOpacity {
    static constexpr unsigned tile=4;
    unsigned width_{},height_{},columns_{};
    std::vector<std::uint16_t> limits_;
    qmap_alpha_support::Image support_;
public:
    pc_material::AlphaRange analyze(std::span<const std::uint32_t> words,unsigned width,unsigned height,bool *binary=nullptr) {
        // Uniform opacity is completely described by the texture's material
        // range. It needs neither per-tile bounds nor a bilinear support map.
        const auto image=words.first(std::size_t(width)*height);
        if(!image.empty()) {
            const auto alpha=image.front()>>24;
            if(std::ranges::all_of(image,[alpha](auto rgba){return (rgba>>24)==alpha;})) {
                *this={};
                if(binary)*binary=(alpha&127u)==0;
                return pc_material::AlphaRange::constant(alpha);
            }
        }
        width_=width;height_=height;columns_=(width+tile-1)/tile;
        limits_.assign(std::size_t(columns_)*((height+tile-1)/tile),0xffu);
        const auto track_support=support_.allocate(width,height);
        unsigned alpha_bits=0;
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            auto &limits=limits_[std::size_t(y/tile)*columns_+x/tile];
            const auto pixel=std::size_t(y)*width+x;
            const unsigned alpha=words[pixel]>>24;
            alpha_bits|=alpha;
            if(track_support && alpha)support_.set_nonzero(pixel);
            const auto low=std::min(unsigned(limits&255u),alpha);
            const auto high=std::max(unsigned(limits>>8),alpha);
            limits=std::uint16_t(low|(high<<8));
        }
        if(binary)*binary=!image.empty() && (alpha_bits&127u)==0;
        return range(0,0,width-1,height-1);
    }

    pc_material::AlphaRange range(unsigned left,unsigned top,unsigned right,unsigned bottom) const {
        if (limits_.empty() || left>right || top>bottom || right>=width_ || bottom>=height_) return {};
        pc_material::AlphaRange result{255,0,true};
        for (unsigned row=top/tile;row<=bottom/tile;++row)
            for (unsigned column=left/tile;column<=right/tile;++column) {
                const auto bounds=limits_[std::size_t(row)*columns_+column];
                result.minimum=std::min(result.minimum,unsigned(bounds&255u));
                result.maximum=std::max(result.maximum,unsigned(bounds>>8));
            }
        return result;
    }

    std::optional<qmap_alpha_support::AtlasFootprint> support(const qmap_alpha_support::Chart &chart) const {
        return support_.support(chart);
    }
};

struct SampledStorageLayout {
    At1VkTextureFormat format{};
    unsigned width{},height{},levels{};
    auto operator<=>(const SampledStorageLayout &) const = default;
};

struct TextureReplacementKey {
    std::weak_ptr<const void> payload;
    // An immutable owner can supply several nonoverlapping views.
    const void *origin{};
    std::array<unsigned,4> layout;
    bool operator<(const TextureReplacementKey &other) const {
        if(payload.owner_before(other.payload))return true;
        if(other.payload.owner_before(payload))return false;
        if(origin!=other.origin)return std::less<const void *>{}(origin,other.origin);
        return layout<other.layout;
    }
};

struct SampledUpload {
    struct Level {
        std::shared_ptr<const void> borrowed;
        std::vector<std::uint32_t> decoded;
        std::span<const std::uint32_t> words;
    };
    using Key=std::variant<native_image::Texture::Key,TextureReplacementKey>;
    SampledStorageLayout layout;
    Key key;
    std::array<Level,7> levels;
    std::uint64_t revision{};
};

struct DecodedTexture {
    const std::uint64_t content_id=[] {
        static std::atomic_uint64_t next{1};
        return next.fetch_add(1,std::memory_order_relaxed);
    }();
    At1VkTexture texture{};
    // Every recorder that can sample these immutable pixels keeps the same
    // one-shot initialization. Cancelling its first consumer leaves it ready
    // for a later source or visual recorder, independently of upload streams.
    ::at1::vulkan::UploadReceipt initialization;
    // Texture identity and opacity belong to the immutable pixels. A retained
    // command can classify or discard them before a recorder needs an image.
    std::unique_ptr<SampledUpload> upload;
    // RGB-only draws can sample these immutable host-visible words directly.
    // A material requiring an image promotes the same publication once.
    At1VkBuffer rgb_words{};
    NativeRgbBinding rgb_binding;
    std::shared_ptr<const native_image::Palette> palette_contents;
    // Immutable sample-domain bound, including all uploaded mip levels.
    // A material can prove ordinary opacity without rereading the image or
    // palette on every source or interpolated draw.
    pc_material::AlphaRange alpha=pc_material::AlphaRange::bytes();
    AtlasOpacity atlas_opacity;
    std::optional<std::uint32_t> uniform_rgb_texel; // first decoded texel when all RGB bytes agree
    bool binary_level_zero{}; // decoded alpha is always 0 or GS unit (128)
    std::uint64_t bytes{};
    void use(At1VkEncoder encoder) {
        if(!encoder && initialization.pending())
            throw std::logic_error("Captured sampled image requires a recording consumer");
        initialization.use(encoder);
    }
    ~DecodedTexture() {
        if(rgb_words)at1VkBufferRelease(rgb_words);
        if(texture)at1VkTextureRelease(texture);
    }
};

inline At1VkTexture allocate_sampled_texture(At1VkDevice device,
        At1VkTextureFormat format,unsigned width,unsigned height,unsigned levels) {
    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.size={width,height,1};
    desc.mipLevelCount=levels;
    desc.format=format;
    desc.usage=At1VkTextureUsage_CopyDst|At1VkTextureUsage_TextureBinding;
    const hitch_history::Scope allocate("sampled-image-allocation","graphics",tail_trace::source_frame,width,height);
    auto texture=at1VkDeviceCreateTexture(device,&desc);
    if(!texture)throw std::runtime_error("Cannot allocate native sampled texture");
    return texture;
}

inline std::shared_ptr<DecodedTexture> make_sampled_texture(At1VkDevice device,
        At1VkTextureFormat format,unsigned width,unsigned height,unsigned levels) {
    auto value=std::make_shared<DecodedTexture>();
    value->texture=allocate_sampled_texture(device,format,width,height,levels);
    return value;
}

inline void upload_sampled_texture(At1VkDevice device,At1VkTexture texture,unsigned level,
        unsigned width,unsigned height,std::span<const std::uint32_t> words) {
    auto copy=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    copy.texture=texture;
    copy.mipLevel=level;
    auto layout=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    const At1VkExtent3D extent{width,height,1};
    if(!at1VkUploadTexture(device,&copy,words.data(),words.size_bytes(),&layout,&extent))
        throw std::runtime_error("Cannot upload native replacement texture");
}

class TextureDecoder {
    using ReleaseBindings=void (*)(const std::shared_ptr<DecodedTexture> &);
    ReleaseBindings release_cached_bindings_{};
    At1VkDevice device_{};
    // One graphics-owned staging stream serves all immutable image recipes.
    // Its reusable pages are independent of any cancellable output recording.
    std::unique_ptr<::at1::vulkan::UploadStream> initialization_;
    std::array<At1VkSampler,4> linear_samplers_{};
    bool supports_bc_{};
    using StorageLayout=SampledStorageLayout;
    using ReplacementKey=TextureReplacementKey;
    struct OwnedEntry;
    using StorageIndex=std::multimap<StorageLayout,OwnedEntry *>;
    StorageIndex storage_;
    struct OwnedEntry {
        // The scene owns live results even after the cache gives up its
        // retention. Forgetting that identity would upload a second copy.
        std::weak_ptr<const void> source;
        std::vector<std::weak_ptr<const native_image::Image>> lower_mips;
        std::optional<std::weak_ptr<const native_image::Palette>> palette_publication;
        std::weak_ptr<DecodedTexture> resident;
        std::shared_ptr<DecodedTexture> retained;
        StorageLayout layout;
        StorageIndex::iterator storage;
        std::uint64_t bytes{};
        OwnedEntry *previous{},*next{};
        void observe(const std::weak_ptr<const void> &payload) {
            if(source.expired())source=payload;
        }
        void observe(const native_image::Texture &input) {
            const auto published=[](const auto &image) -> const auto & {
                return image->pixel_source ? image->pixel_source : image;
            };
            if(source.expired())source=published(input.images[0]);
            if (input.palette && (!palette_publication || palette_publication->expired()))
                palette_publication=input.palette;
            lower_mips.resize(input.levels-1);
            for(unsigned i=1;i<input.levels;++i)
                if(lower_mips[i-1].expired())lower_mips[i-1]=published(input.images[i]);
        }
        bool has_live_source() const {
            // A mip or CLUT change can retire an entire sampled revision
            // while the base-level image continues to be used by the game.
            if(source.expired() || (palette_publication && palette_publication->expired()))return false;
            return std::ranges::none_of(lower_mips,[](const auto &mip){return mip.expired();});
        }
    };
    std::map<native_image::Texture::Key,OwnedEntry> owned_;
    native_image::Texture::Key owned_cursor_{};
    using HdImage=std::shared_ptr<const ::at1::image::Data>;
    std::map<ReplacementKey,OwnedEntry> replacements_;
    ReplacementKey replacement_cursor_{};
    OwnedEntry *oldest_{},*newest_{};
    std::uint64_t retained_bytes_{},budget_evictions_{};
    std::uint64_t budget_=96ull<<20;
    void unlink(OwnedEntry &entry) {
        if(entry.previous)entry.previous->next=entry.next;
        else oldest_=entry.next;
        if(entry.next)entry.next->previous=entry.previous;
        else newest_=entry.previous;
        entry.previous=entry.next=nullptr;
    }
    void append(OwnedEntry &entry) {
        entry.previous=newest_;entry.next=nullptr;
        if(newest_)newest_->next=&entry;
        else oldest_=&entry;
        newest_=&entry;
    }
    void unretain(OwnedEntry &entry) {
        storage_.erase(entry.storage);
        unlink(entry);
        retained_bytes_-=entry.bytes;
        entry.retained.reset();
    }
    void make_room(std::uint64_t incoming) {
        if(incoming>budget_)return; // required oversized leases do not replace the cache
        while(oldest_ && retained_bytes_+incoming>budget_) {
            auto &old=*oldest_;
            unretain(old);
            ++budget_evictions_;
        }
    }
    void retain(OwnedEntry &entry,const std::shared_ptr<DecodedTexture> &value) {
        if(entry.retained) {
            if(newest_!=&entry) {unlink(entry);append(entry);}
        } else if(value->bytes<=budget_) {
            make_room(value->bytes);
            entry.storage=storage_.emplace(entry.layout,&entry);
            entry.retained=value;
            append(entry);
            retained_bytes_+=value->bytes;
        }
    }
    template<class Map,class SourceOwner>
    std::shared_ptr<DecodedTexture> reuse(Map &entries,const typename Map::key_type &key,
                                          const SourceOwner &source,bool sample) {
        const auto found=entries.find(key);
        if(found==entries.end())return {};
        if(auto value=found->second.resident.lock()) {
            // A history hit can republish identical bytes after their previous
            // logical lifetime ended, while the decoded allocation is still warm.
            found->second.observe(source);
            // A source recipe can touch an existing retention entry. Adding
            // a new entry can evict images and therefore belongs to sampling.
            if(found->second.retained || (sample && (value->texture || value->rgb_words)))
                retain(found->second,value);
            return value;
        }
        entries.erase(found);
        return {};
    }
    template<class Map,class SourceOwner>
    void remember(Map &entries,const typename Map::key_type &key,const std::shared_ptr<DecodedTexture> &value,
                  const SourceOwner &source,StorageLayout layout) {
        auto &entry=entries.try_emplace(key).first->second;
        entry.layout=layout;entry.observe(source);
        entry.resident=value;entry.bytes=value->bytes;
        if(value->texture || value->rgb_words)retain(entry,value);
    }
    template<class Map>
    void prune(Map &entries,typename Map::key_type &cursor,bool retire_unused_rgb=true) {
        // Bounded cold-admission cleanup also retires weak oversized entries.
        const auto count=std::min<std::size_t>(8,entries.size());
        for(std::size_t i=0;i<count && !entries.empty();++i) {
            auto old=entries.upper_bound(cursor);
            if(old==entries.end())old=entries.begin();
            cursor=old->first;
            auto &entry=old->second;
            if(retire_unused_rgb && entry.retained && entry.retained->rgb_words && !entry.has_live_source())
                unretain(entry);
            if(entry.resident.expired())entries.erase(old);
        }
    }
    At1VkTexture take_retired(const StorageLayout &layout) {
        prune(owned_,owned_cursor_);
        prune(replacements_,replacement_cursor_);
        // Identity cleanup is incremental. Physical allocation is decided by
        // every compatible retained image, including entries in the other cache.
        const auto [begin,end]=storage_.equal_range(layout);
        for(auto candidate=begin;candidate!=end;++candidate) {
            auto &entry=*candidate->second;
            if(!entry.retained->texture || entry.has_live_source())continue;
            if(entry.retained.use_count()!=1 && release_cached_bindings_)
                release_cached_bindings_(entry.retained);
            if(entry.retained.use_count()!=1)continue;
            // The cache may drop its own descriptor. A still-recorded draw
            // retains the native image independently and prevents recycling.
            entry.retained->rgb_binding.reset();
            if(auto texture=at1VkTakeRetiredSampledTexture(&entry.retained->texture,
                    layout.format,layout.width,layout.height,layout.levels)) {
                unretain(entry);
                return texture;
            }
        }
        return {};
    }
public:
    struct CacheUsage { std::uint64_t bytes,budget_evictions;std::size_t entries; };
    CacheUsage cache_usage() const noexcept {
        // Evicting cache retention does not free an in-flight scene's lease.
        std::uint64_t live=0;
        for(const auto &[key,entry]:owned_)if(!entry.resident.expired())live+=entry.bytes;
        for(const auto &[key,entry]:replacements_)if(!entry.resident.expired())live+=entry.bytes;
        return {live,budget_evictions_,owned_.size()+replacements_.size()};
    }
    explicit TextureDecoder(ReleaseBindings release_cached_bindings=nullptr)
        :release_cached_bindings_(release_cached_bindings) {}
    TextureDecoder(const TextureDecoder &)=delete;
    TextureDecoder &operator=(const TextureDecoder &)=delete;
    ~TextureDecoder() {reset();}
    void reset() {
        oldest_=newest_=nullptr;
        storage_.clear();owned_.clear();replacements_.clear();
        initialization_.reset();
        owned_cursor_={};replacement_cursor_={};
        retained_bytes_=0;device_=nullptr;supports_bc_=false;
        for(auto &sampler:linear_samplers_) {
            if(sampler)at1VkSamplerRelease(sampler);
            sampler=nullptr;
        }
    }
    bool init(At1VkDevice device,bool discrete_adapter=false) {
        if(device_!=device) {
            reset();device_=device;
            supports_bc_=at1VkDeviceHasFeature(device_,At1VkFeatureName_TextureCompressionBC);
            for(unsigned address=0;address<linear_samplers_.size();++address) {
                auto desc=AT1_VK_SAMPLER_DESCRIPTOR_INIT;
                desc.addressModeU=(address&1u) ? At1VkAddressMode_ClampToEdge : At1VkAddressMode_Repeat;
                desc.addressModeV=(address&2u) ? At1VkAddressMode_ClampToEdge : At1VkAddressMode_Repeat;
                desc.minFilter=desc.magFilter=At1VkFilterMode_Linear;
                linear_samplers_[address]=at1VkDeviceCreateSampler(device_,&desc);
                if(!linear_samplers_[address]) {reset();return false;}
            }
        }
        budget_=(discrete_adapter ? 256ull : 96ull)<<20;
        return device_;
    }
    At1VkSampler sampler(const std::uint32_t *setup) const {
        const auto address=setup ? ((setup[7]>>24)&1u)|((setup[7]>>25)&2u) : 0u;
        return linear_samplers_[address];
    }
    // Decode the immutable source image and its selected palette only on
    // admission. Region address modes can extend the physical source beyond
    // TEX0. Pad irregular mip chains and extend their edge texels so a native
    // mip can store every authored ceil-halved source level.
    std::shared_ptr<DecodedTexture> prepare(const native_image::Texture &source,bool sample=false) {
        const auto key=source.decoded_key();
        if(auto value=reuse(owned_,key,source,sample))return value;
        if(!sample)prune(owned_,owned_cursor_,false);
        const hitch_history::Scope prepare("texture-prepare","graphics",tail_trace::source_frame,
            source.images[0] ? source.images[0]->id : 0,std::uint64_t(source.width)*source.height);
        const auto mip_extent=1u<<(source.levels-1);
        auto width=source.width,height=source.height;
        if(source.levels>1) {
            width=std::bit_ceil(width);
            height=std::bit_ceil(height);
            if(std::max(width,height)<mip_extent)width=mip_extent;
        }
        auto value=std::make_shared<DecodedTexture>();
        auto &upload=*(value->upload=std::make_unique<SampledUpload>());
        upload.layout={At1VkTextureFormat_RGBA8Unorm,width,height,source.levels};
        upload.key=key;
        upload.revision=source.images[0]->pixels->revision;
        pc_material::AlphaRange alpha;
        AtlasOpacity atlas_opacity;
        const bool atlas=source.levels==1 && source.palette;
        bool binary_level_zero=false;
        std::uint64_t bytes=0;
        for(unsigned i=0;i<source.levels;++i) {
            const auto w=std::max(1u,(source.width+(1u<<i)-1)>>i);
            const auto h=std::max(1u,(source.height+(1u<<i)-1)>>i);
            const auto physical_w=std::max(1u,width>>i);
            const auto physical_h=std::max(1u,height>>i);
            const auto &image=*source.images[i];
            auto &level=upload.levels[i];
            auto &words=level.words;
            if(image.raw_rgba() && w==physical_w && h==physical_h && w==image.width &&
               h<=image.height && std::uint64_t(image.width)*image.height==image.pixels->samples.size()) {
                // A vertical crop is a prefix; a narrower row or padded mip is not.
                level.borrowed=image.pixels;
                words=std::span(image.pixels->samples).first(std::size_t(w)*h);
            } else {
                const hitch_history::Scope decode("texture-decode","graphics",tail_trace::source_frame,
                    image.pixels->revision,source.palette ? source.palette->revision : 0);
                auto decoded=native_image::decode(image,source.palette.get(),
                    std::uint64_t(source.texa&255u)|(std::uint64_t((source.texa>>8)&255u)<<32),
                    source.aem,w,h,source.palette_format,source.palette_first);
                if(!decoded)throw std::runtime_error("Incomplete native image resource");
                level.decoded=std::move(*decoded);
                words=level.decoded;
            }
            auto *binary=i==0 ? &binary_level_zero : nullptr;
            {
                const hitch_history::Scope opacity("texture-alpha-coverage","graphics",tail_trace::source_frame,
                    image.pixels->revision,source.palette ? source.palette->revision : 0);
                const auto level_alpha=atlas ? atlas_opacity.analyze(words,w,h,binary) :
                    pc_material::alpha_range(words,binary);
                alpha=i ? pc_material::unite(alpha,level_alpha) : level_alpha;
                if (source.levels==1 && std::ranges::all_of(words,[first=words.front()](auto word) {
                        return ((word^first)&0xffffffu)==0;
                    })) value->uniform_rgb_texel=words.front();
            }
            if(w!=physical_w || h!=physical_h) {
                // Expand from the last row so later destinations cannot
                // overwrite the original rows that are still needed.
                auto &expanded=level.decoded;
                expanded.resize(std::size_t(physical_w)*physical_h);
                for(unsigned y=physical_h;y--;) {
                    auto *row=expanded.data()+std::size_t(std::min(y,h-1))*w;
                    auto *target=expanded.data()+std::size_t(y)*physical_w;
                    const auto edge=row[w-1];
                    if(target!=row)std::move_backward(row,row+w,target+w);
                    std::fill(target+w,target+physical_w,edge);
                }
                words=expanded;
            }
            bytes+=words.size_bytes();
        }
        value->bytes=bytes;
        value->alpha=alpha;
        value->binary_level_zero=binary_level_zero;
        value->atlas_opacity=std::move(atlas_opacity);
        // The interner only holds weak palette identities. Keep the identity
        // reusable as long as the corresponding sampled result can be reused.
        if(source.palette)value->palette_contents=source.palette->contents.lock();
        remember(owned_,key,value,source,upload.layout);
        return value;
    }

    // Compatibility callers outside a recording scope retain the eager
    // device-upload API. Runtime consumers pass their encoder, including cache
    // hits; a pending captured image cannot be consumed through the old API.
    std::shared_ptr<DecodedTexture> acquire(const native_image::Texture &source,At1VkEncoder encoder=nullptr,
            bool retain_only=false) {
        auto value=prepare(source,true);
        image(value,encoder,retain_only);
        return value;
    }

    std::shared_ptr<DecodedTexture> acquire_rgb_surface(unsigned width,unsigned height,const ::at1::hd::BlockPayload &pixels,
            At1VkEncoder encoder=nullptr) {
        if(!width || !height || std::uint64_t(width)*height!=pixels.size())
            throw std::invalid_argument("Invalid native RGB dimensions");
        const ReplacementKey key{pixels.storage_identity(),pixels.data(),{width,height,4,false}};
        auto value=reuse(replacements_,key,key.payload,true);
        if(value && (value->rgb_words || value->texture)) {
            value->use(encoder);
            return value;
        }
        prune(replacements_,replacement_cursor_);
        const auto bytes=std::uint64_t(pixels.size())*sizeof(std::uint32_t);
        make_room(bytes);
        if(!value) {
            value=std::make_shared<DecodedTexture>();
            value->alpha={};
        }
        auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        desc.label={"native RGB surface image",24};desc.size=bytes;
        desc.usage=At1VkBufferUsage_Storage|At1VkBufferUsage_CopySrc;
        desc.memory=At1VkMemory_Upload;
        using Buffer=std::unique_ptr<std::remove_pointer_t<At1VkBuffer>,decltype(&at1VkBufferRelease)>;
        Buffer buffer(at1VkDeviceCreateBuffer(device_,&desc),at1VkBufferRelease);
        auto *mapped=buffer ? at1VkBufferHostPointer(buffer.get()) : nullptr;
        if(!mapped)throw std::runtime_error("Cannot map immutable RGB pixels");
        std::memcpy(mapped,pixels.data(),bytes);
        if(!at1VkBufferFlush(buffer.get(),0,bytes))
            throw std::runtime_error("Cannot publish immutable RGB pixels");
        value->rgb_words=buffer.release();
        if(value->upload)value->upload->levels[0]={};
        value->bytes=bytes;
        remember(replacements_,key,value,key.payload,{At1VkTextureFormat_RGBA8Unorm,width,height,1});
        return value;
    }

    std::shared_ptr<DecodedTexture> prepare_replacement(const HdImage &source,bool exact_alpha,bool sample=false) {
        auto value=prepare_replacement(source->width,source->height,source->format,source->blocks,exact_alpha,sample);
        if(!value->alpha.known)
            value->alpha=pc_material::alpha_range({source->blocks.data(),source->blocks.size()});
        return value;
    }

    std::shared_ptr<DecodedTexture> acquire_replacement(const HdImage &source,bool exact_alpha,At1VkEncoder encoder=nullptr,
            bool retain_only=false) {
        auto value=prepare_replacement(source,exact_alpha,true);
        image(value,encoder,retain_only);
        return value;
    }

    // World preparation keeps its existing eager image admission. It may
    // precede the actual encoder, so retain the initialization with the image
    // and let every raster consumer claim it, without delaying materialization.
    At1VkTexture image(const std::shared_ptr<DecodedTexture> &value,At1VkEncoder encoder=nullptr,bool retain_only=false) {
        if(value->texture) {
            if(!retain_only)value->use(encoder);
            return value->texture;
        }
        if(!value->upload)throw std::logic_error("Sampled image has no prepared upload");
        const auto &upload=*value->upload;
        const auto [format,width,height,levels]=upload.layout;
        using Image=std::unique_ptr<std::remove_pointer_t<At1VkTexture>,decltype(&at1VkTextureRelease)>;
        Image texture(nullptr,at1VkTextureRelease);
        const auto populate=[&] {
            texture.reset(take_retired(upload.layout));
            if(!value->rgb_words)make_room(value->bytes);
            // Fresh initial layouts and every uploaded level belong to one
            // receipt. Recycled allocations keep the same pixel dependency.
            if(!texture)texture.reset(allocate_sampled_texture(device_,format,width,height,levels));
            if(value->rgb_words) {
                auto to=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
                to.texture=texture.get();
                const auto layout=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;
                const At1VkExtent3D extent{width,height,1};
                if(!at1VkUploadTextureFromBuffer(device_,&to,value->rgb_words,&layout,&extent))
                    throw std::runtime_error("Cannot promote immutable RGB pixels to a sampled texture");
            } else if(std::holds_alternative<native_image::Texture::Key>(upload.key)) {
                std::array<At1VkRgba8MipData,7> mips{};
                for(unsigned i=0;i<levels;++i) {
                    const auto words=upload.levels[i].words;
                    mips[i]={words.data(),words.size()};
                }
                const hitch_history::Scope copy("texture-mip-upload","graphics",tail_trace::source_frame,
                    upload.revision,value->bytes);
                if(!at1VkUploadRgba8MipChain(device_,texture.get(),levels,mips.data()))
                    throw std::runtime_error("Cannot upload native sampled texture");
            } else upload_sampled_texture(device_,texture.get(),0,width,height,upload.levels[0].words);
        };
        ::at1::vulkan::UploadReceipt initialized;
        if(encoder || retain_only) {
            if(!initialization_)initialization_=std::make_unique<::at1::vulkan::UploadStream>(device_);
            auto capture=initialization_->capture();
            populate();
            initialized=capture.seal();
        } else populate();
        // Publish only the complete image and its dependency. A failed
        // capture leaves both the CPU staging and RGB fallback available.
        const auto key=std::move(value->upload->key);
        value->initialization=std::move(initialized);
        value->texture=texture.release();
        if(value->rgb_words) {
            value->rgb_binding.reset();
            at1VkBufferRelease(std::exchange(value->rgb_words,nullptr));
        }
        value->upload.reset();
        if(const auto *original=std::get_if<native_image::Texture::Key>(&key))
            retain(owned_.at(*original),value);
        else retain(replacements_.at(std::get<ReplacementKey>(key)),value);
        if(!retain_only)value->use(encoder);
        return value->texture;
    }

private:
    std::shared_ptr<DecodedTexture> prepare_replacement(unsigned width,unsigned height,unsigned source_format,
            const ::at1::hd::BlockPayload &pixels,bool exact_alpha,bool sample) {
        const bool compressed=source_format<=3;
        // BC3 hardware interpolation can move an integer alpha across a
        // coverage/PABE boundary. Decode that material once during admission.
        const bool transcode=compressed && (!supports_bc_ || (source_format==3 && exact_alpha));
        const ReplacementKey key{pixels.storage_identity(),pixels.data(),
            {width,height,source_format,transcode}};
        if(auto value=reuse(replacements_,key,key.payload,sample)) {
            if(value->rgb_words && !value->upload) {
                value->upload=std::make_unique<SampledUpload>();
                value->upload->layout={At1VkTextureFormat_RGBA8Unorm,width,height,1};
                value->upload->key=key;
            }
            return value;
        }
        if(!sample)prune(replacements_,replacement_cursor_,false);
        const hitch_history::Scope prepare("texture-replacement-prepare","graphics",tail_trace::source_frame,
            pixels.size()*sizeof(std::uint32_t),std::uint64_t(width)*height);
        const At1VkTextureFormat formats[]{At1VkTextureFormat_BC1RGBAUnorm,At1VkTextureFormat_BC2RGBAUnorm,
            At1VkTextureFormat_BC3RGBAUnorm,At1VkTextureFormat_RGBA8Unorm,At1VkTextureFormat_BGRA8Unorm};
        if(source_format<1 || source_format>std::size(formats))
            throw std::runtime_error("Invalid native replacement texture format");
        auto format=formats[source_format-1];
        auto value=std::make_shared<DecodedTexture>();
        auto &upload=*(value->upload=std::make_unique<SampledUpload>());
        auto &level=upload.levels[0];
        pc_material::AlphaRange alpha{255,0,true};
        if(transcode) {
            format=At1VkTextureFormat_RGBA8Unorm;
            const auto count=std::size_t(width)*height;
            auto rgba=std::make_shared_for_overwrite<std::uint32_t[]>(count);
            const std::span decoded{rgba.get(),count};
            const ::at1::dds::View image{width,height,source_format,pixels};
            // Measure the completed block rows while they're hot. Once both byte
            // extrema have occurred, the rest of the image only needs decoding.
            for(unsigned y=0;y<height;) {
                const bool need_bounds=alpha!=pc_material::AlphaRange::bytes();
                const auto rows=need_bounds ? std::min(4u,height-y) : height-y;
                const auto band=decoded.subspan(std::size_t(y)*width,std::size_t(rows)*width);
                ::at1::dds::decode_region(image,0,y,width,rows,band);
                if(need_bounds)alpha=pc_material::unite(alpha,pc_material::alpha_range(band));
                y+=rows;
            }
            level.borrowed=std::move(rgba);
            level.words=decoded;
        } else {
            level.borrowed=key.payload.lock();
            level.words={pixels.data(),pixels.size()};
            if(compressed) {
                // The final DDS block already owns the padded texels. Keep the
                // authored extent in its sampling chart, including odd edges.
                width=(width+3u)&~3u;
                height=(height+3u)&~3u;
            }
        }
        upload.layout={format,width,height,1};
        upload.key=key;
        value->bytes=level.words.size_bytes();
        // An RGB-only consumer never examines alpha. Original uncompressed
        // words are still available when a material first needs their bounds.
        // Transcoded words are temporary and must be classified here.
        if(transcode)value->alpha=alpha;
        else if(!compressed)value->alpha={};
        remember(replacements_,key,value,key.payload,upload.layout);
        return value;
    }

};
}
