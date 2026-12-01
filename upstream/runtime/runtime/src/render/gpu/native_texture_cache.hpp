#pragma once
// Immutable source images own their decoded texture storage. No source address,
// packed memory, page revision or GPU palette slot enters this cache.
#include <at1/hal.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <list>
#include <map>
#include <memory>
#include <stdexcept>
#include <vector>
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

struct DecodedTexture {
    At1HalBuffer pixels{},levels{};
    // Retain an interned palette's identity while its decoded derivative
    // can still be reused by the cache or an in-flight consumer.
    std::shared_ptr<const native_image::Palette> palette;
    std::uint64_t bytes{};
    std::uint32_t width{},height{},level_count{};
    ~DecodedTexture() {
        if(pixels)at1HalBufferRelease(pixels);
        if(levels)at1HalBufferRelease(levels);
    }
};

class TextureDecoder {
    At1HalDevice device_{};
    struct LevelEntry { At1HalBuffer buffer{}; std::uint64_t used{}; };
    std::map<std::array<std::uint32_t,32>,LevelEntry> level_buffers_;
    std::uint64_t level_clock_{};
    using Key=native_image::Texture::Key;
    std::list<Key> recent_;
    struct OwnedEntry {
        std::shared_ptr<DecodedTexture> texture;
        std::list<Key>::iterator recent;
    };
    std::map<Key,OwnedEntry> owned_;
    std::uint64_t owned_bytes_{},budget_evictions_{};
    std::uint64_t budget_=96ull<<20;
    static At1HalStringView text(const char *value) { return {value,std::strlen(value)}; }
    At1HalBuffer buffer(std::uint64_t bytes,At1HalBufferUsage usage,const void *initial=nullptr) {
        auto desc=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        desc.label=text("native decoded texture");
        desc.size=bytes;desc.usage=usage;desc.mappedAtCreation=initial!=nullptr;
        auto value=at1HalDeviceCreateBuffer(device_,&desc);
        if(!value)throw std::runtime_error("Cannot allocate native decoded texture");
        if(initial) {
            auto dst=at1HalBufferGetMappedRange(value,0,bytes);
            if(!dst) {at1HalBufferRelease(value);throw std::runtime_error("Cannot initialize native texture descriptor");}
            std::memcpy(dst,initial,bytes);at1HalBufferUnmap(value);
        }
        return value;
    }
    void make_room(std::uint64_t incoming) {
        while(!owned_.empty() && owned_bytes_+incoming>budget_) {
            const auto oldest=owned_.find(recent_.back());
            owned_bytes_-=oldest->second.texture->bytes;
            owned_.erase(oldest);
            recent_.pop_back();
            ++budget_evictions_;
        }
    }
    // Descriptors depend only on dimensions and mip count, not on source
    // address or palette generation. Cap the interned table; live textures
    // (and recorded bindings) retain their own immutable references.
    At1HalBuffer retain_levels(const std::array<std::uint32_t,32> &levels) {
        if(auto found=level_buffers_.find(levels);found!=level_buffers_.end()) {
            found->second.used=++level_clock_;
            at1HalBufferAddRef(found->second.buffer);
            return found->second.buffer;
        }
        constexpr std::size_t level_budget=64; // same maximum interned buffers
        if(level_buffers_.size()>=level_budget) {
            const auto oldest=std::min_element(level_buffers_.begin(),level_buffers_.end(),
                [](const auto &a,const auto &b) {return a.second.used<b.second.used;});
            at1HalBufferRelease(oldest->second.buffer);
            level_buffers_.erase(oldest);
        }
        auto &group=level_buffers_[levels];
        try {
            group={buffer(sizeof(levels),At1HalBufferUsage_Storage,levels.data()),++level_clock_};
        } catch(...) {
            level_buffers_.erase(levels);
            throw;
        }
        at1HalBufferAddRef(group.buffer);return group.buffer;
    }
    void clear_levels() {
        for(const auto &entry:level_buffers_)at1HalBufferRelease(entry.second.buffer);
        level_buffers_.clear();level_clock_=0;
    }

public:
    struct CacheUsage { std::uint64_t bytes,budget_evictions; };
    CacheUsage cache_usage() const noexcept {return {owned_bytes_,budget_evictions_};}
    TextureDecoder()=default;
    TextureDecoder(const TextureDecoder &)=delete;
    TextureDecoder &operator=(const TextureDecoder &)=delete;
    ~TextureDecoder() {reset();}
    void reset() {
        owned_.clear();recent_.clear();clear_levels();owned_bytes_=0;device_=nullptr;
    }
    bool init(At1HalDevice device,bool discrete_adapter=false) {
        if(device_!=device) {reset();device_=device;}
        budget_=(discrete_adapter ? 256ull : 96ull)<<20;
        return device_!=nullptr;
    }
    // Source-owned texels are decoded once per immutable image/palette value.
    // Mapped creation uploads the complete result without a packed IMAGE,
    // swizzle dispatch, CLUT dispatch, page proof or native-overlay import.
    std::shared_ptr<DecodedTexture> acquire(const native_image::Texture &source) {
        const auto key=source.key();
        if(auto it=owned_.find(key);it!=owned_.end()) {
            recent_.splice(recent_.begin(),recent_,it->second.recent);
            return it->second.texture;
        }
        std::array<std::uint32_t,32> levels{};
        std::vector<std::uint32_t> pixels;
        unsigned tiles=0;
        for(unsigned i=0;i<source.levels;++i) {
            const auto w=std::max(1u,(source.width+(1u<<i)-1)>>i);
            const auto h=std::max(1u,(source.height+(1u<<i)-1)>>i);
            auto decoded=native_image::decode(*source.images[i],source.palette.get(),
                std::uint64_t(source.texa&255u)|(std::uint64_t((source.texa>>8)&255u)<<32),
                source.aem,w,h,source.palette_format,source.palette_first);
            if(!decoded)throw std::runtime_error("Incomplete native image resource");
            tiles+=((w+7)/8)*((h+7)/8);
            levels[i*4]=static_cast<unsigned>(pixels.size());levels[i*4+1]=w;levels[i*4+2]=h;levels[i*4+3]=tiles;
            pixels.insert(pixels.end(),decoded->begin(),decoded->end());
        }
        for(unsigned i=source.levels;i<8;++i)std::copy_n(levels.data(),4,levels.data()+i*4);
        auto value=std::make_shared<DecodedTexture>();
        value->width=source.width;value->height=source.height;value->level_count=source.levels;
        value->palette=source.palette;
        value->bytes=pixels.size()*4+sizeof levels;
        // Release idle victims before the next allocation. Queued work
        // still owns its leases; the budget covers cache-owned bytes only.
        const bool cacheable=value->bytes<=budget_;
        if(cacheable)make_room(value->bytes);
        value->levels=retain_levels(levels);
        value->pixels=buffer(pixels.size()*4,At1HalBufferUsage_Storage|At1HalBufferUsage_CopySrc,pixels.data());
        if(!cacheable)return value;
        const auto recent=recent_.insert(recent_.begin(),key);
        try { owned_.emplace(key,OwnedEntry{value,recent}); }
        catch(...) { recent_.erase(recent); throw; }
        owned_bytes_+=value->bytes;
        return value;
    }

};
}
