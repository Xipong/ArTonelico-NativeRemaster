#pragma once
// Immutable source images own their decoded texture storage. No source address,
// packed memory, page revision or GPU palette slot enters this cache.
#include <at1/hal.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <span>
#include <stdexcept>
#include <variant>
#include <vector>
#include "at1_hd_textures.hpp"
#include "native_image_binding.hpp"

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

inline bool source_texture_has_alpha_test(const std::uint32_t *setup) {
    constexpr unsigned alpha_test=64u,alpha_blend=8u,pabe=1024u;
    return ((setup[0]&alpha_test)!=0u && (setup[7]&7u)>1u) ||
        (setup[0]&(pabe|alpha_blend))==(pabe|alpha_blend);
}

struct DecodedTexture {
    At1HalTexture texture{};
    At1HalTextureView view{};
    // Keep an interned palette's identity alive with the sampled result.
    std::shared_ptr<const native_image::Palette> palette;
    std::uint64_t bytes{};
    ~DecodedTexture() {
        if(view)at1HalTextureViewRelease(view);
        if(texture)at1HalTextureRelease(texture);
    }
};

inline std::shared_ptr<DecodedTexture> make_sampled_texture(At1HalDevice device,
        At1HalTextureFormat format,unsigned width,unsigned height,unsigned levels) {
    auto desc=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    desc.size={width,height,1};
    desc.mipLevelCount=levels;
    desc.sampleCount=1;
    desc.format=format;
    desc.usage=At1HalTextureUsage_CopyDst|At1HalTextureUsage_TextureBinding;
    auto value=std::make_shared<DecodedTexture>();
    value->texture=at1HalDeviceCreateTexture(device,&desc);
    if(value->texture)value->view=at1HalTextureCreateView(value->texture,nullptr);
    if(!value->view)throw std::runtime_error("Cannot allocate native sampled texture");
    return value;
}

inline void upload_sampled_texture(At1HalQueue queue,At1HalTexture texture,unsigned level,
        unsigned width,unsigned height,std::span<const std::uint32_t> words) {
    auto copy=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
    copy.texture=texture;
    copy.mipLevel=level;
    auto layout=AT1_HAL_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    const At1HalExtent3D extent{width,height,1};
    at1HalQueueWriteTexture(queue,&copy,words.data(),words.size_bytes(),&layout,&extent);
}

class TextureDecoder {
    At1HalDevice device_{};
    At1HalQueue queue_{};
    std::array<At1HalSampler,4> linear_samplers_{};
    bool supports_bc_{};
    using Key=native_image::Texture::Key;
    using HdImage=std::shared_ptr<const ::at1::hd::Image>;
    struct ReplacementKey {
        std::weak_ptr<const void> payload;
        const void *origin{};
        std::array<unsigned,4> layout;
        bool operator<(const ReplacementKey &other) const {
            if(payload.owner_before(other.payload))return true;
            if(other.payload.owner_before(payload))return false;
            if(origin!=other.origin)return std::less<const void *>{}(origin,other.origin);
            return layout<other.layout;
        }
    };
    using Recent=std::list<std::variant<Key,ReplacementKey>>;
    struct OwnedEntry {
        std::shared_ptr<DecodedTexture> texture;
        Recent::iterator recent;
    };
    Recent recent_;
    std::map<Key,OwnedEntry> owned_;
    std::map<ReplacementKey,OwnedEntry> replacements_;
    std::uint64_t owned_bytes_{},budget_evictions_{};
    std::uint64_t budget_=96ull<<20;

    template<class Map>
    void erase_oldest(Map &cache,const typename Map::key_type &key) {
        auto oldest=cache.find(key);
        owned_bytes_-=oldest->second.texture->bytes;
        cache.erase(oldest);
    }
    void make_room(std::uint64_t incoming) {
        while(!recent_.empty() && owned_bytes_+incoming>budget_) {
            if(const auto *key=std::get_if<Key>(&recent_.back())) erase_oldest(owned_,*key);
            else erase_oldest(replacements_,std::get<ReplacementKey>(recent_.back()));
            recent_.pop_back();
            ++budget_evictions_;
        }
    }
    template<class Map>
    void remember(Map &cache,const typename Map::key_type &key,const std::shared_ptr<DecodedTexture> &texture) {
        const auto recent=recent_.emplace(recent_.begin(),key);
        try { cache.emplace(key,OwnedEntry{texture,recent}); }
        catch(...) { recent_.erase(recent); throw; }
        owned_bytes_+=texture->bytes;
    }

public:
    struct CacheUsage { std::uint64_t bytes,budget_evictions; };
    CacheUsage cache_usage() const noexcept {return {owned_bytes_,budget_evictions_};}
    TextureDecoder()=default;
    TextureDecoder(const TextureDecoder &)=delete;
    TextureDecoder &operator=(const TextureDecoder &)=delete;
    ~TextureDecoder() {reset();}
    void reset() {
        owned_.clear();replacements_.clear();recent_.clear();
        owned_bytes_=0;device_=nullptr;queue_=nullptr;supports_bc_=false;
        for(auto &sampler:linear_samplers_) {
            if(sampler)at1HalSamplerRelease(sampler);
            sampler=nullptr;
        }
    }
    bool init(At1HalDevice device,At1HalQueue queue,bool discrete_adapter=false) {
        if(device_!=device) {
            reset();device_=device;queue_=queue;
            supports_bc_=at1HalDeviceHasFeature(device_,At1HalFeatureName_TextureCompressionBC);
            for(unsigned address=0;address<linear_samplers_.size();++address) {
                auto desc=AT1_HAL_SAMPLER_DESCRIPTOR_INIT;
                desc.addressModeU=(address&1u) ? At1HalAddressMode_ClampToEdge : At1HalAddressMode_Repeat;
                desc.addressModeV=(address&2u) ? At1HalAddressMode_ClampToEdge : At1HalAddressMode_Repeat;
                desc.minFilter=desc.magFilter=At1HalFilterMode_Linear;
                linear_samplers_[address]=at1HalDeviceCreateSampler(device_,&desc);
                if(!linear_samplers_[address]) {reset();return false;}
            }
        }
        budget_=(discrete_adapter ? 256ull : 96ull)<<20;
        return device_ && queue_;
    }
    At1HalSampler sampler(const std::uint32_t *setup) const {
        const auto address=setup ? ((setup[7]>>24)&1u)|((setup[7]>>25)&2u) : 0u;
        return linear_samplers_[address];
    }
    // Decode the immutable source image and its selected palette only on
    // admission. Region address modes can extend the physical source beyond
    // TEX0. Pad irregular mip chains and extend their edge texels so a native
    // mip can store every authored ceil-halved source level.
    std::shared_ptr<DecodedTexture> acquire(const native_image::Texture &source) {
        const auto key=source.key();
        if(auto it=owned_.find(key);it!=owned_.end()) {
            recent_.splice(recent_.begin(),recent_,it->second.recent);
            return it->second.texture;
        }
        const auto mip_extent=1u<<(source.levels-1);
        auto width=source.width,height=source.height;
        if(source.levels>1) {
            width=std::bit_ceil(width);
            height=std::bit_ceil(height);
            if(std::max(width,height)<mip_extent)width=mip_extent;
        }
        std::uint64_t bytes=0;
        for(unsigned i=0;i<source.levels;++i)
            bytes+=std::uint64_t(std::max(1u,width>>i))*std::max(1u,height>>i)*sizeof(std::uint32_t);
        // Release idle victims before allocation. Recorded work retains its
        // own leases. Oversized textures remain usable outside the cache.
        const bool cacheable=bytes<=budget_;
        if(cacheable)make_room(bytes);
        auto value=make_sampled_texture(device_,At1HalTextureFormat_RGBA8Unorm,width,height,source.levels);
        value->bytes=bytes;
        value->palette=source.palette;
        for(unsigned i=0;i<source.levels;++i) {
            const auto w=std::max(1u,(source.width+(1u<<i)-1)>>i);
            const auto h=std::max(1u,(source.height+(1u<<i)-1)>>i);
            const auto physical_w=std::max(1u,width>>i);
            const auto physical_h=std::max(1u,height>>i);
            auto decoded=native_image::decode(*source.images[i],source.palette.get(),
                std::uint64_t(source.texa&255u)|(std::uint64_t((source.texa>>8)&255u)<<32),
                source.aem,w,h,source.palette_format,source.palette_first);
            if(!decoded)throw std::runtime_error("Incomplete native image resource");
            if(w!=physical_w || h!=physical_h) {
                std::vector<std::uint32_t> padded(std::size_t(physical_w)*physical_h);
                for(unsigned y=0;y<physical_h;++y) {
                    const auto *row=decoded->data()+std::size_t(std::min(y,h-1))*w;
                    auto *target=padded.data()+std::size_t(y)*physical_w;
                    std::copy_n(row,w,target);
                    std::fill(target+w,target+physical_w,row[w-1]);
                }
                std::swap(*decoded,padded);
            }
            upload_sampled_texture(queue_,value->texture,i,physical_w,physical_h,*decoded);
        }
        if(cacheable)remember(owned_,key,value);
        return value;
    }

    std::shared_ptr<DecodedTexture> acquire_replacement(const HdImage &source,bool exact_alpha) {
        const bool compressed=source->format<=3;
        // BC3 hardware interpolation can move an integer alpha across a
        // coverage/PABE boundary. Decode that material once during admission.
        const bool transcode=compressed && (!supports_bc_ || (source->format==3 && exact_alpha));
        const ReplacementKey key{source->blocks.storage_identity(),source->blocks.data(),
            {source->width,source->height,source->format,transcode}};
        if(auto it=replacements_.find(key);it!=replacements_.end()) {
            recent_.splice(recent_.begin(),recent_,it->second.recent);
            return it->second.texture;
        }
        const At1HalTextureFormat formats[]{At1HalTextureFormat_BC1RGBAUnorm,At1HalTextureFormat_BC2RGBAUnorm,
            At1HalTextureFormat_BC3RGBAUnorm,At1HalTextureFormat_RGBA8Unorm,At1HalTextureFormat_BGRA8Unorm};
        if(source->format<1 || source->format>std::size(formats))
            throw std::runtime_error("Invalid native replacement texture format");
        auto width=source->width,height=source->height;
        auto format=formats[source->format-1];
        std::span<const std::uint32_t> words{source->blocks.data(),source->blocks.size()};
        std::vector<std::uint32_t> rgba;
        if(transcode) {
            format=At1HalTextureFormat_RGBA8Unorm;
            rgba.resize(std::size_t(width)*height);
            for(unsigned y=0;y<height;++y)
                for(unsigned x=0;x<width;++x)
                    rgba[std::size_t(y)*width+x]=::at1::hd::decode_texel(*source,x,y);
            words=rgba;
        } else if(compressed) {
            // The final DDS block already owns the padded texels. Keep the
            // authored extent in its sampling chart, including odd edges.
            width=(width+3u)&~3u;
            height=(height+3u)&~3u;
        }
        const auto bytes=words.size_bytes();
        const bool cacheable=bytes<=budget_;
        if(cacheable)make_room(bytes);
        auto value=make_sampled_texture(device_,format,width,height,1);
        value->bytes=bytes;
        upload_sampled_texture(queue_,value->texture,0,width,height,words);
        if(cacheable)remember(replacements_,key,value);
        return value;
    }

};
}
