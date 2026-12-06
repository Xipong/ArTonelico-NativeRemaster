#pragma once
// Immutable source images own their decoded texture storage. No source address,
// packed memory, page revision or GPU palette slot enters this cache.
#include <at1/vulkan.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <stdexcept>
#include <utility>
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

inline std::pair<unsigned,unsigned> source_texture_extent(const std::uint32_t *s) {
    const auto dimension=[](unsigned exponent,unsigned mode,std::uint32_t region) {
        auto size=1u<<std::min(exponent,11u);
        if(mode>=2u) {
            const auto lo=region&1023u,hi=(region>>16)&1023u;
            size=std::max(size,(mode==3u ? (lo|hi) : std::max(lo,hi))+1u);
        }
        return size;
    };
    return {dimension(s[15]&255u,(s[7]>>24)&3u,s[18]),dimension(s[15]>>8,(s[7]>>26)&3u,s[19])};
}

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

    std::optional<qmap_alpha_support::Bounds> support(const qmap_alpha_support::Chart &chart) const {
        return support_.support(chart);
    }
};

struct DecodedTexture {
    At1VkTexture texture{};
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
    bool binary_level_zero{}; // decoded alpha is always 0 or GS unit (128)
    std::uint64_t bytes{};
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
    std::array<At1VkSampler,4> linear_samplers_{};
    bool supports_bc_{};
    struct StorageLayout {
        At1VkTextureFormat format{};
        unsigned width{},height{},levels{};
        auto operator<=>(const StorageLayout &) const = default;
    };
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
    using HdImage=std::shared_ptr<const ::at1::hd::Image>;
    struct ReplacementKey {
        std::weak_ptr<const void> payload;
        // An immutable owner can supply several nonoverlapping views.
        const void *origin{};
        std::array<unsigned,4> layout;
        bool operator<(const ReplacementKey &other) const {
            if(payload.owner_before(other.payload))return true;
            if(other.payload.owner_before(payload))return false;
            if(origin!=other.origin)return std::less<const void *>{}(origin,other.origin);
            return layout<other.layout;
        }
    };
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
                                          const SourceOwner &source) {
        const auto found=entries.find(key);
        if(found==entries.end())return {};
        if(auto value=found->second.resident.lock()) {
            // A history hit can republish identical bytes after their previous
            // logical lifetime ended, while the decoded allocation is still warm.
            found->second.observe(source);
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
        retain(entry,value);
    }
    template<class Map>
    void prune(Map &entries,typename Map::key_type &cursor) {
        // Bounded cold-admission cleanup also retires weak oversized entries.
        const auto count=std::min<std::size_t>(8,entries.size());
        for(std::size_t i=0;i<count && !entries.empty();++i) {
            auto old=entries.upper_bound(cursor);
            if(old==entries.end())old=entries.begin();
            cursor=old->first;
            auto &entry=old->second;
            if(entry.retained && entry.retained->rgb_words && !entry.has_live_source())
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
    std::shared_ptr<DecodedTexture> sampled(const StorageLayout &layout,std::uint64_t bytes) {
        auto result=std::make_shared<DecodedTexture>();
        result->texture=take_retired(layout);
        make_room(bytes);
        if(!result->texture)
            result->texture=allocate_sampled_texture(device_,layout.format,layout.width,layout.height,layout.levels);
        return result;
    }

public:
    struct CacheUsage { std::uint64_t bytes,budget_evictions; };
    CacheUsage cache_usage() const noexcept {
        // Evicting cache retention does not free an in-flight scene's lease.
        std::uint64_t live=0;
        for(const auto &[key,entry]:owned_)if(!entry.resident.expired())live+=entry.bytes;
        for(const auto &[key,entry]:replacements_)if(!entry.resident.expired())live+=entry.bytes;
        return {live,budget_evictions_};
    }
    explicit TextureDecoder(ReleaseBindings release_cached_bindings=nullptr)
        :release_cached_bindings_(release_cached_bindings) {}
    TextureDecoder(const TextureDecoder &)=delete;
    TextureDecoder &operator=(const TextureDecoder &)=delete;
    ~TextureDecoder() {reset();}
    void reset() {
        oldest_=newest_=nullptr;
        storage_.clear();owned_.clear();replacements_.clear();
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
    std::shared_ptr<DecodedTexture> acquire(const native_image::Texture &source) {
        const auto key=source.decoded_key();
        if(auto value=reuse(owned_,key,source))return value;
        const hitch_history::Scope prepare("texture-prepare","graphics",tail_trace::source_frame,
            source.images[0] ? source.images[0]->id : 0,std::uint64_t(source.width)*source.height);
        const auto mip_extent=1u<<(source.levels-1);
        auto width=source.width,height=source.height;
        if(source.levels>1) {
            width=std::bit_ceil(width);
            height=std::bit_ceil(height);
            if(std::max(width,height)<mip_extent)width=mip_extent;
        }
        std::array<std::vector<std::uint32_t>,7> pixels;
        std::array<At1VkRgba8MipData,7> mips{};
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
            std::span<const std::uint32_t> words;
            if(image.raw_rgba() && w==physical_w && h==physical_h && w==image.width &&
               h<=image.height && std::uint64_t(image.width)*image.height==image.pixels->samples.size()) {
                // Source leases outlive the synchronous Vulkan copy into queue staging.
                // A vertical crop is a prefix; a narrower row or padded mip is not.
                words=std::span(image.pixels->samples).first(std::size_t(w)*h);
            } else {
                const hitch_history::Scope decode("texture-decode","graphics",tail_trace::source_frame,
                    image.pixels->revision,source.palette ? source.palette->revision : 0);
                auto decoded=native_image::decode(image,source.palette.get(),
                    std::uint64_t(source.texa&255u)|(std::uint64_t((source.texa>>8)&255u)<<32),
                    source.aem,w,h,source.palette_format,source.palette_first);
                if(!decoded)throw std::runtime_error("Incomplete native image resource");
                pixels[i]=std::move(*decoded);
                words=pixels[i];
            }
            auto *binary=i==0 ? &binary_level_zero : nullptr;
            {
                const hitch_history::Scope opacity("texture-alpha-coverage","graphics",tail_trace::source_frame,
                    image.pixels->revision,source.palette ? source.palette->revision : 0);
                const auto level_alpha=atlas ? atlas_opacity.analyze(words,w,h,binary) :
                    pc_material::alpha_range(words,binary);
                alpha=i ? pc_material::unite(alpha,level_alpha) : level_alpha;
            }
            if(w!=physical_w || h!=physical_h) {
                // Expand from the last row so later destinations cannot
                // overwrite the original rows that are still needed.
                auto &level=pixels[i];
                level.resize(std::size_t(physical_w)*physical_h);
                for(unsigned y=physical_h;y--;) {
                    auto *row=level.data()+std::size_t(std::min(y,h-1))*w;
                    auto *target=level.data()+std::size_t(y)*physical_w;
                    const auto edge=row[w-1];
                    if(target!=row)std::move_backward(row,row+w,target+w);
                    std::fill(target+w,target+physical_w,edge);
                }
                words=level;
            }
            mips[i]={words.data(),words.size()};
            bytes+=words.size_bytes();
        }
        const StorageLayout layout{At1VkTextureFormat_RGBA8Unorm,width,height,source.levels};
        auto value=sampled(layout,bytes);
        {
            const hitch_history::Scope upload("texture-mip-upload","graphics",tail_trace::source_frame,
                source.images[0]->pixels->revision,bytes);
            if(!at1VkUploadRgba8MipChain(device_,value->texture,source.levels,mips.data()))
                throw std::runtime_error("Cannot upload native sampled texture");
        }
        value->bytes=bytes;
        value->alpha=alpha;
        value->binary_level_zero=binary_level_zero;
        value->atlas_opacity=std::move(atlas_opacity);
        // The interner only holds weak palette identities. Keep the identity
        // reusable as long as the corresponding sampled result can be reused.
        if(source.palette)value->palette_contents=source.palette->contents.lock();
        remember(owned_,key,value,source,layout);
        return value;
    }

    std::shared_ptr<DecodedTexture> acquire_rgb_surface(unsigned width,unsigned height,const ::at1::hd::BlockPayload &pixels) {
        if(!width || !height || std::uint64_t(width)*height!=pixels.size())
            throw std::invalid_argument("Invalid native RGB dimensions");
        const ReplacementKey key{pixels.storage_identity(),pixels.data(),{width,height,4,false}};
        if(auto value=reuse(replacements_,key,key.payload))return value;
        prune(replacements_,replacement_cursor_);
        const auto bytes=std::uint64_t(pixels.size())*sizeof(std::uint32_t);
        make_room(bytes);
        auto value=std::make_shared<DecodedTexture>();
        auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        desc.label={"native RGB surface image",24};desc.size=bytes;
        desc.usage=At1VkBufferUsage_Storage|At1VkBufferUsage_CopySrc;
        desc.memory=At1VkMemory_Upload;
        value->rgb_words=at1VkDeviceCreateBuffer(device_,&desc);
        auto *mapped=value->rgb_words ? at1VkBufferHostPointer(value->rgb_words) : nullptr;
        if(!mapped)throw std::runtime_error("Cannot map immutable RGB pixels");
        std::memcpy(mapped,pixels.data(),bytes);
        if(!at1VkBufferFlush(value->rgb_words,0,bytes))
            throw std::runtime_error("Cannot publish immutable RGB pixels");
        value->bytes=bytes;
        value->alpha={};
        remember(replacements_,key,value,key.payload,{At1VkTextureFormat_RGBA8Unorm,width,height,1});
        return value;
    }

    std::shared_ptr<DecodedTexture> acquire_replacement(const HdImage &source,bool exact_alpha) {
        auto value=materialize_replacement(source->width,source->height,source->format,source->blocks,exact_alpha);
        if(value->rgb_words) {
            auto to=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
            const StorageLayout storage{At1VkTextureFormat_RGBA8Unorm,source->width,source->height,1};
            to.texture=take_retired(storage);
            if(!to.texture)to.texture=allocate_sampled_texture(device_,storage.format,storage.width,storage.height,1);
            const auto layout=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;
            const At1VkExtent3D extent{source->width,source->height,1};
            if(!at1VkUploadTextureFromBuffer(device_,&to,value->rgb_words,&layout,&extent)) {
                at1VkTextureRelease(to.texture);
                throw std::runtime_error("Cannot promote immutable RGB pixels to a sampled texture");
            }
            value->texture=to.texture;
            value->rgb_binding.reset();
            at1VkBufferRelease(std::exchange(value->rgb_words,nullptr));
        }
        if(!value->alpha.known)
            value->alpha=pc_material::alpha_range({source->blocks.data(),source->blocks.size()});
        return value;
    }

private:
    std::shared_ptr<DecodedTexture> materialize_replacement(unsigned width,unsigned height,unsigned source_format,
                                                          const ::at1::hd::BlockPayload &pixels,bool exact_alpha) {
        const bool compressed=source_format<=3;
        // BC3 hardware interpolation can move an integer alpha across a
        // coverage/PABE boundary. Decode that material once during admission.
        const bool transcode=compressed && (!supports_bc_ || (source_format==3 && exact_alpha));
        const ReplacementKey key{pixels.storage_identity(),pixels.data(),
            {width,height,source_format,transcode}};
        if(auto value=reuse(replacements_,key,key.payload))return value;
        const hitch_history::Scope prepare("texture-replacement-prepare","graphics",tail_trace::source_frame,
            pixels.size()*sizeof(std::uint32_t),std::uint64_t(width)*height);
        const At1VkTextureFormat formats[]{At1VkTextureFormat_BC1RGBAUnorm,At1VkTextureFormat_BC2RGBAUnorm,
            At1VkTextureFormat_BC3RGBAUnorm,At1VkTextureFormat_RGBA8Unorm,At1VkTextureFormat_BGRA8Unorm};
        if(source_format<1 || source_format>std::size(formats))
            throw std::runtime_error("Invalid native replacement texture format");
        auto format=formats[source_format-1];
        std::span<const std::uint32_t> words{pixels.data(),pixels.size()};
        std::unique_ptr<std::uint32_t[]> rgba;
        pc_material::AlphaRange alpha{255,0,true};
        if(transcode) {
            format=At1VkTextureFormat_RGBA8Unorm;
            const auto count=std::size_t(width)*height;
            rgba=std::make_unique_for_overwrite<std::uint32_t[]>(count);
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
            words=decoded;
        } else if(compressed) {
            // The final DDS block already owns the padded texels. Keep the
            // authored extent in its sampling chart, including odd edges.
            width=(width+3u)&~3u;
            height=(height+3u)&~3u;
        }
        const StorageLayout layout{format,width,height,1};
        auto value=sampled(layout,words.size_bytes());
        upload_sampled_texture(device_,value->texture,0,width,height,words);
        value->bytes=words.size_bytes();
        // An RGB-only consumer never examines alpha. Original uncompressed
        // words are still available when a material first needs their bounds.
        // Transcoded words are temporary and must be classified here.
        if(transcode)value->alpha=alpha;
        else if(!compressed)value->alpha={};
        remember(replacements_,key,value,key.payload,layout);
        return value;
    }

};
}
