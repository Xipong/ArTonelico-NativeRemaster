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
At1HalBool at1HalQueueWriteRgba8MipChain(At1HalQueue,At1HalTexture texture,
                                      std::uint32_t count,const At1HalRgba8MipData *mips) {
    require(count==texture->desc.mipLevelCount,"upload covers the declared mip chain");
    allocated_bytes-=bytes(texture);
    texture->mips.resize(count);
    for(unsigned i=0;i<count;++i)
        texture->mips[i].assign(mips[i].pixels,mips[i].pixels+mips[i].wordCount);
    allocated_bytes+=bytes(texture);++uploads;
    return true;
}
void at1HalQueueWriteTexture(At1HalQueue,const At1HalTexelCopyTextureInfo *destination,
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

void alpha_bounds() {
    Fixture f;
    auto source=f.native(1,2,2,0x80765432u);
    const auto first=f.decoder.acquire(source);
    require(first->alpha.is(128),"native decoded alpha has its own proof");
    const auto changed=f.decoder.acquire(f.native(1,2,2,0x20765432u));
    require(changed->alpha.is(32) && first->alpha.is(128),"image revisions cannot retain stale alpha proof");
    source.levels=2;
    source.images[1]=f.native(2,1,1,0x00765432u).images[0];
    const auto mip=f.decoder.acquire(source);
    require(mip->alpha.low==0 && mip->alpha.high==128,"alpha proof includes a transparent lower mip");

    const std::array<std::uint8_t,4> indices{0,1,0,1};
    source.images[0]=f.images.upload({3},{2,2,0x13},indices);
    source.levels=1;
    std::array<unsigned,512> palette{};
    palette[0]=0x80123456;palette[1]=0x80654321;
    source.palette=f.images.intern_palette(palette,std::bitset<512>{}.set());
    const auto indexed=f.decoder.acquire(source);
    require(indexed->alpha.is(128),"unused transparent palette entries do not defeat a valid proof");
    palette[1]&=0xffffff;
    source.palette=f.images.intern_palette(palette,std::bitset<512>{}.set());
    const auto updated=f.decoder.acquire(source);
    require(updated->alpha.low==0 && updated->alpha.high==128 && indexed->alpha.is(128),
            "new palette alpha cannot mutate an older sampled lease");

    source.palette.reset();source.texa=128u|(128u<<8);
    const std::array<std::uint8_t,8> rgb5{0,0,1,0,0,128,255,255};
    source.images[0]=f.images.upload({4},{2,2,2},rgb5);
    const auto texa=f.decoder.acquire(source);
    require(texa->alpha.is(128),"TEXA expansion contributes the decoded alpha proof");
    source.aem=true;
    const auto aem=f.decoder.acquire(source);
    require(aem->alpha.low==0 && aem->alpha.high==128 && texa->alpha.is(128),
            "AEM black transparency invalidates only the new texture proof");

    const auto hd=f.decoder.acquire_replacement(f.replacement(2,2,0x40332211),true);
    require(hd->alpha.is(64),"replacement RGBA uses its own alpha instead of stock texture bounds");
}

void alpha_proofs() {
    namespace a=hw::material_alpha;
    unsigned setup[60]{};
    setup[0]=2u|64u|8192u;
    const auto test=[](unsigned mode,unsigned value,unsigned ref) {
        switch(mode) {
        case 0:return false;case 1:return true;case 2:return value<ref;
        case 3:return value<=ref;case 4:return value==ref;case 5:return value>=ref;
        case 6:return value>ref;default:return value!=ref;
        }
    };
    for(auto bounds:{a::Range{0,255},a::Range{128,128},a::Range{32,128},a::Range{127,129},a::Range{256,508}})
        for(unsigned mode=0;mode<8;++mode)for(unsigned ref=0;ref<256;++ref) {
            setup[7]=mode;setup[8]=ref;
            if(a::always_pass(setup,bounds))
                for(unsigned value=bounds.low;value<=bounds.high;++value)
                    require(test(mode,value,ref),"interval alpha proof admitted a failing sample");
        }
    // Independent scalar shading checks every tint for constant byte alpha,
    // then a range of varying vertices/texture taps for all four TFX modes.
    for(unsigned vertex=0;vertex<256;vertex+=17)
        for(unsigned texel=0;texel<256;texel+=17)
            for(unsigned tint=0;tint<256;++tint)for(unsigned mode=0;mode<4;++mode) {
                setup[7]=mode<<20;
                const auto proof=a::shade(setup,a::tint({vertex,vertex},tint),{texel,texel});
                const unsigned v=unsigned(float(vertex)*float(tint)/128.f+.001f);
                const unsigned expected=mode==0 ? std::min(v*texel/128,255u) :
                    mode==2 ? std::min(v+texel,255u) : texel;
                require(proof.is(expected),"constant source alpha proof disagrees with shading");
            }
    for(unsigned mode=0;mode<4;++mode)for(unsigned tint=0;tint<256;++tint) {
        setup[7]=mode<<20;
        const auto bounds=a::shade(setup,a::tint({31,129},tint),{11,137});
        for(unsigned blend=0;blend<65;++blend) {
            const unsigned v=unsigned((31.f+(129.f-31.f)*float(blend)/64.f)*float(tint)/128.f);
            const unsigned t=unsigned(11.f+(137.f-11.f)*float(64-blend)/64.f+.5f);
            const unsigned result=mode==0 ? std::min(v*t/128,255u) : mode==2 ? std::min(v+t,255u) : t;
            require(bounds.low<=result && result<=bounds.high,"varying source alpha escaped its proof");
        }
    }
    setup[0]=8u|64u|2048u;setup[3]=1;setup[7]=(0x44u<<12)|5u;setup[8]=96;
    unsigned mask{};
    require(a::source_over_is_copy(setup,{128,128},mask) && mask==7,"unit alpha source-over copy proof");
    require(!a::source_over_is_copy(setup,{32,128},mask),"fading alpha cannot reuse opaque copy proof");
    setup[4]=1;
    require(!a::source_over_is_copy(setup,{128,128},mask),"partial byte mask requires destination bits");
    setup[4]=0;setup[8]=129;
    require(!a::source_over_is_copy(setup,{128,128},mask),"failing AFAIL cannot become unconditional copy");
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
}

int main(int argc,char **argv) {
    if(argc!=2)return 2;
    const std::string_view test=argv[1];
    if(test=="native-leases")native_leases();
    else if(test=="replacement-leases")replacement_leases();
    else if(test=="alpha-bounds")alpha_bounds();
    else if(test=="alpha-proofs")alpha_proofs();
    else if(test=="oversized-native")oversized(false);
    else if(test=="oversized-replacement")oversized(true);
    else return 2;
    require(allocated_textures==0 && allocated_bytes==0,"all decoded storage is released at shutdown");
    std::printf("PASS %s\n",argv[1]);
}
