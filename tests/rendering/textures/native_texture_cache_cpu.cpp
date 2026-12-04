// Production resource decoding and admission; only the HAL allocation/upload
// boundary is replaced with observable texture bytes. No GPU is required.
#include "native_texture_cache.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string_view>

struct At1HalDeviceImpl {};
struct At1HalQueueImpl {};
struct At1HalSamplerImpl {};
struct At1HalTextureImpl {
    At1HalTextureDescriptor desc;
    unsigned references{1};
    std::vector<std::vector<std::uint32_t>> mips;
};
struct At1HalTextureViewImpl { At1HalTexture texture; };

namespace {
std::uint64_t uploads{}, allocated_bytes{}, allocated_textures{};
std::uint64_t bytes(At1HalTexture texture) {
    std::uint64_t count{};
    for (const auto &mip:texture->mips) count+=mip.size()*sizeof(std::uint32_t);
    return count;
}
void require(bool condition,const char *message) {
    if(!condition) {std::fprintf(stderr,"FAIL %s\n",message);std::abort();}
}
void expect(At1HalTexture texture,std::uint32_t color) {
    require(texture && texture->mips.size()==1,"one uploaded image available to its consumer");
    require(std::all_of(texture->mips[0].begin(),texture->mips[0].end(),
        [color](auto pixel){return pixel==color;}),"retained texture contains the exact source pixels");
}
}

extern "C" {
At1HalBool at1HalDeviceHasFeature(At1HalDevice,At1HalFeatureName feature) {
    return feature==At1HalFeatureName_TextureCompressionBC;
}
At1HalSampler at1HalDeviceCreateSampler(At1HalDevice,const At1HalSamplerDescriptor*) {
    return new At1HalSamplerImpl;
}
void at1HalSamplerRelease(At1HalSampler sampler) {delete sampler;}
At1HalTexture at1HalDeviceCreateTexture(At1HalDevice,const At1HalTextureDescriptor *desc) {
    ++allocated_textures;
    return new At1HalTextureImpl{*desc,1,{}};
}
At1HalTextureView at1HalTextureCreateView(At1HalTexture texture,const At1HalTextureViewDescriptor*) {
    ++texture->references;
    return new At1HalTextureViewImpl{texture};
}
void at1HalTextureRelease(At1HalTexture texture) {
    if(!--texture->references) {
        --allocated_textures;
        allocated_bytes-=bytes(texture);
        delete texture;
    }
}
void at1HalTextureViewRelease(At1HalTextureView view) {
    at1HalTextureRelease(view->texture);delete view;
}
At1HalBool at1HalQueueWriteRgba8MipChain(At1HalDevice,At1HalTexture texture,
                                      std::uint32_t count,const At1HalRgba8MipData *mips) {
    require(count==texture->desc.mipLevelCount,"upload covers the declared mip chain");
    allocated_bytes-=bytes(texture);
    texture->mips.resize(count);
    for(unsigned i=0;i<count;++i)
        texture->mips[i].assign(mips[i].pixels,mips[i].pixels+mips[i].wordCount);
    allocated_bytes+=bytes(texture);++uploads;
    return true;
}
void at1HalQueueWriteTexture(At1HalDevice,const At1HalTexelCopyTextureInfo *destination,
                            const void *data,std::size_t count,const At1HalTexelCopyBufferLayout*,
                            const At1HalExtent3D *extent) {
    auto texture=destination->texture;
    require(texture->desc.format==At1HalTextureFormat_RGBA8Unorm && count%4==0,
            "replacement fixture uses exact RGBA8 bytes");
    require(count==std::uint64_t(extent->width)*extent->height*4,"complete replacement upload");
    allocated_bytes-=bytes(texture);
    texture->mips.resize(destination->mipLevel+1);
    const auto *pixels=static_cast<const std::uint32_t*>(data);
    texture->mips[destination->mipLevel].assign(pixels,pixels+count/4);
    allocated_bytes+=bytes(texture);++uploads;
}
}

namespace {
namespace hw=ps2::renderer::gpu::hw;
namespace source=hw::native_image;
struct Fixture {
    At1HalDeviceImpl device;
    At1HalQueueImpl queue;
    source::Registry images;
    hw::TextureDecoder decoder;
    Fixture() {require(decoder.init(&device,&queue),"initialize decoder");}
    source::Texture native(std::uint64_t object,unsigned width,unsigned height,std::uint32_t color) {
        const std::vector<std::uint32_t> pixels(std::size_t(width)*height,color);
        source::Texture texture;
        texture.width=width;texture.height=height;
        texture.images[0]=images.upload({object},{width,height,0},
            {reinterpret_cast<const std::uint8_t*>(pixels.data()),pixels.size()*4});
        require(bool(texture.images[0]),"native source publication");
        return texture;
    }
    auto replacement(unsigned width,unsigned height,std::uint32_t color) {
        auto value=std::make_shared<at1::hd::Image>();
        value->width=width;value->height=height;value->format=4;
        value->blocks=std::vector<std::uint32_t>(std::size_t(width)*height,color);
        return value;
    }
    void native_pressure() {
        // A 112 MiB working set exceeds the normal 96 MiB cache, irrespective
        // of any particular entry count or eviction algorithm.
        for(unsigned i=0;i<7;++i) {
            auto texture=native(100+i,2048,2048,0x80000000u+i);
            decoder.acquire(texture);
            images.release({100+i});
        }
    }
    void replacement_pressure() {
        for(unsigned i=0;i<7;++i)
            decoder.acquire_replacement(replacement(2048,2048,0x80010000u+i),false);
    }
};

void native_leases() {
    Fixture f;
    auto texture=f.native(1,8,8,0x80446688u);
    auto retained=f.decoder.acquire(texture);
    const auto handle=retained->texture;
    f.replacement_pressure();
    const auto before=uploads;
    require(f.decoder.acquire(texture)->texture==handle,
            "a live native result is reused after replacement cache pressure");
    require(uploads==before,"a retained native result is not uploaded again");
    expect(handle,0x80446688u);
    require(f.decoder.cache_usage().bytes==allocated_bytes,
            "live native leases remain part of the decoded memory usage");

    const auto changed=f.native(1,8,8,0x80112233u);
    const auto next=f.decoder.acquire(changed);
    require(next->texture!=handle,"a changed image has independent decoded storage");
    expect(next->texture,0x80112233u);expect(handle,0x80446688u);
    f.images.release({1});
    expect(handle,0x80446688u);
}

void replacement_leases() {
    Fixture f;
    const auto image=f.replacement(8,8,0x80abcde0u);
    auto retained=f.decoder.acquire_replacement(image,false);
    const auto handle=retained->texture;
    f.native_pressure();
    const auto before=uploads;
    require(f.decoder.acquire_replacement(image,false)->texture==handle,
            "a live replacement is reused after native cache pressure");
    require(uploads==before,"a retained replacement is not uploaded again");
    expect(handle,0x80abcde0u);
    require(f.decoder.cache_usage().bytes==allocated_bytes,
            "live replacement leases remain part of the decoded memory usage");
    // Let admission reclaim storage after the consumer releases its lease.
    retained.reset();
    f.native_pressure();
    require(f.decoder.cache_usage().bytes==allocated_bytes,
            "expired leases do not reserve decoded memory forever");
    const auto reacquired=f.decoder.acquire_replacement(image,false);
    expect(reacquired->texture,0x80abcde0u);
}

void oversized(bool replacement) {
    Fixture f;
    const auto small=f.native(1,8,8,0x80a1b2c3u);
    const auto small_handle=f.decoder.acquire(small)->texture;
    const auto before_large=uploads;
    std::shared_ptr<hw::DecodedTexture> large;
    std::shared_ptr<at1::hd::Image> hd;
    source::Texture native;
    if(replacement) {
        hd=f.replacement(8192,4096,0x80765432u);
        large=f.decoder.acquire_replacement(hd,false);
    } else {
        native=f.native(2,8192,4096,0x80765432u);
        large=f.decoder.acquire(native);
    }
    require(uploads==before_large+1,"oversized resource uploads on first admission");
    const auto before=uploads;
    require(f.decoder.acquire(small)->texture==small_handle,
            "an oversized resource does not evict an unrelated small resident image");
    auto same=replacement ? f.decoder.acquire_replacement(hd,false) : f.decoder.acquire(native);
    require(same->texture==large->texture,"an oversized live result retains its reusable identity");
    require(uploads==before,"both small and oversized live results reuse their uploads");
    expect(small_handle,0x80a1b2c3u);expect(large->texture,0x80765432u);
    require(f.decoder.cache_usage().bytes==allocated_bytes,
            "oversized live storage is counted even when it is not retained by the cache");
    const std::weak_ptr<hw::DecodedTexture> retired=large;
    same.reset();large.reset();
    require(retired.expired(),"oversized storage is released with its last consumer");
    require(f.decoder.cache_usage().bytes==allocated_bytes,
            "expired oversized storage leaves the live memory accounting");
}

void alpha_bounds() {
    Fixture f;
    auto texture=f.native(1,2,2,0x40112233u);
    const std::uint32_t mip=0xc0445566u;
    texture.levels=2;
    texture.images[1]=f.images.upload({2},{1,1,0},
        {reinterpret_cast<const std::uint8_t*>(&mip),sizeof mip});
    const auto retained=f.decoder.acquire(texture);
    require(retained->alpha==hw::pc_material::AlphaRange{64,192,true},
            "opacity bound must include a brighter authored mip");
    const auto before=uploads;
    require(f.decoder.acquire(texture)==retained && uploads==before,
            "unchanged opacity proof must retain the existing texture upload");

    const std::uint32_t changed_mip=0x80445566u;
    texture.images[1]=f.images.upload({2},{1,1,0},
        {reinterpret_cast<const std::uint8_t*>(&changed_mip),sizeof changed_mip});
    const auto changed=f.decoder.acquire(texture);
    require(changed->alpha==hw::pc_material::AlphaRange{64,128,true},
            "new mip contents must publish a new opacity proof");
    require(retained->alpha==hw::pc_material::AlphaRange{64,192,true},
            "retained interpolation input lost its original opacity proof");

    const std::array<std::uint8_t,4> indices{0,1,0,1};
    source::Texture indexed;
    indexed.width=indexed.height=2;
    indexed.images[0]=f.images.upload({3},{2,2,0x13},indices);
    std::array<std::uint32_t,512> palette{};
    std::bitset<512> valid;valid.set(0);valid.set(1);
    palette[0]=0x00445566u;palette[1]=0x80445566u;
    indexed.palette=f.images.intern_palette(palette,valid);
    const auto old_palette=f.decoder.acquire(indexed);
    require(old_palette->alpha==hw::pc_material::AlphaRange{0,128,true},
            "indexed opacity must use its selected immutable palette");
    palette[1]=0xe0445566u;
    indexed.palette=f.images.intern_palette(palette,valid);
    const auto new_palette=f.decoder.acquire(indexed);
    require(new_palette->alpha==hw::pc_material::AlphaRange{0,224,true} &&
            old_palette->alpha==hw::pc_material::AlphaRange{0,128,true},
            "palette replacement must not rewrite a retained opacity domain");

    // The alpha proof belongs to decoded CT16 pixels, not to the storage
    // format or a prior lease with the same source tile and different TEXA/AEM.
    source::Texture rgb5;
    rgb5.width=rgb5.height=2;
    const std::array<std::uint8_t,8> texels{0,0,1,0,0,128,255,255};
    rgb5.images[0]=f.images.upload({4},{2,2,2},texels);
    rgb5.texa=64u|(192u<<8);
    const auto texa=f.decoder.acquire(rgb5);
    require(texa->alpha==hw::pc_material::AlphaRange{64,192,true},
            "CT16 opacity proof uses both expanded TEXA values");
    rgb5.aem=true;
    const auto aem=f.decoder.acquire(rgb5);
    require(aem!=texa && aem->alpha==hw::pc_material::AlphaRange{0,192,true} &&
            texa->alpha==hw::pc_material::AlphaRange{64,192,true},
            "AEM black transparency changes only the new sampled lease");

    const auto hd=f.replacement(2,2,0x60445566u);
    require(f.decoder.acquire_replacement(hd,false)->alpha==hw::pc_material::AlphaRange::constant(96),
            "uncompressed replacement opacity should be proved with its upload");
}
}

int main(int argc,char **argv) {
    if(argc!=2)return 2;
    const std::string_view test=argv[1];
    if(test=="native-leases")native_leases();
    else if(test=="replacement-leases")replacement_leases();
    else if(test=="oversized-native")oversized(false);
    else if(test=="oversized-replacement")oversized(true);
    else if(test=="alpha-bounds")alpha_bounds();
    else return 2;
    require(allocated_textures==0 && allocated_bytes==0,"all decoded storage is released at shutdown");
    std::printf("PASS %s\n",argv[1]);
}
