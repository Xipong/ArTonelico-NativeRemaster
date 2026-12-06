// Sampled image admission, eviction and immutable revisions on native Vulkan.
#include "../../vulkan_offscreen.hpp"
#include "native_texture_cache.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string_view>

// Give the diagnostic readback transfer access to the actual sampled allocation.
extern "C" At1VkTexture __real_at1VkDeviceCreateTexture(At1VkDevice,const At1VkTextureDescriptor*);
static unsigned allocations;
extern "C" At1VkTexture __wrap_at1VkDeviceCreateTexture(At1VkDevice device,const At1VkTextureDescriptor *input) {
    auto desc=*input;
    desc.usage |= At1VkTextureUsage_CopySrc;
    ++allocations;
    return __real_at1VkDeviceCreateTexture(device,&desc);
}

namespace {
namespace hw=ps2::renderer::gpu::hw;
namespace source=hw::native_image;
using vulkan_test::require;
using Encoder = vulkan_test::Owned<At1VkEncoder,at1VkEncoderRelease>;

std::vector<std::uint32_t> pixels(const vulkan_test::Gpu &gpu,At1VkTexture texture,unsigned mip=0) {
    require(texture && mip<at1VkTextureGetMipLevelCount(texture),"sampled mip exists");
    const auto width=std::max(1u,at1VkTextureGetWidth(texture)>>mip);
    const auto height=std::max(1u,at1VkTextureGetHeight(texture)>>mip);
    std::vector<std::uint32_t> result(std::size_t(width)*height);
    const auto size=result.size()*sizeof(result[0]);
    const auto receipt=gpu.buffer(size,At1VkBufferUsage_CopyDst,nullptr,At1VkMemory_Readback);
    Encoder commands(at1VkBeginEncoding(gpu.device.get()));
    auto source=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    source.texture=texture;source.mipLevel=mip;
    auto dest=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
    dest.buffer=receipt.get();dest.layout={0,width*4,height};
    const At1VkExtent3D extent{width,height,1};
    at1VkEncoderCopyTextureToBuffer(commands.get(),&source,&dest,&extent);
    gpu.read_buffer(receipt.get(),size,result.data(),gpu.submit(commands.get()));
    return result;
}
void expect(const vulkan_test::Gpu &gpu,At1VkTexture texture,std::uint32_t color) {
    const auto actual=pixels(gpu,texture);
    require(std::ranges::all_of(actual,[&](auto value){return value==color;}),
            "retained texture contains the exact source pixels");
}
struct Fixture {
    vulkan_test::Gpu gpu{"vulkan-cpu"};
    source::Registry images;
    hw::TextureDecoder decoder;
    Fixture() {require(decoder.init(gpu.device.get()),"initialize decoder");}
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
    const auto before=allocations;
    require(f.decoder.acquire(texture)->texture==handle,
            "a live native result is reused after replacement cache pressure");
    require(allocations==before,"a retained native result is not allocated again");
    const auto alias=f.native(77,8,8,0x80446688u);
    require(alias.images[0]->id!=texture.images[0]->id && f.decoder.acquire(alias)==retained &&
            allocations==before,"identical pixels from a different transfer must share the resident GPU image");
    expect(f.gpu,handle,0x80446688u);
    require(f.decoder.cache_usage().bytes>=retained->bytes,
            "live native leases remain part of the decoded memory usage");

    const auto changed=f.native(1,8,8,0x80112233u);
    const auto next=f.decoder.acquire(changed);
    require(next->texture!=handle,"a changed image has independent decoded storage");
    expect(f.gpu,next->texture,0x80112233u);expect(f.gpu,handle,0x80446688u);
    f.images.release({1});
    expect(f.gpu,handle,0x80446688u);
}

void retired_sampled_storage() {
    Fixture f;
    auto original=f.native(1,8,8,0x80446688u);
    auto pixels_owner=f.decoder.acquire(original);
    const auto handle=pixels_owner->texture;
    expect(f.gpu,handle,0x80446688u);
    // The encoded read owns this exact revision until submission completes.
    const auto readback=f.gpu.buffer(256,At1VkBufferUsage_CopyDst,nullptr,At1VkMemory_Readback);
    Encoder commands(at1VkBeginEncoding(f.gpu.device.get()));
    auto src=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    src.texture=handle;
    auto dst=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer=readback.get();
    dst.layout={0,32,8};
    const At1VkExtent3D extent{8,8,1};
    at1VkEncoderCopyTextureToBuffer(commands.get(),&src,&dst,&extent);
    original={};
    pixels_owner.reset();
    f.images.release({1}); // leave the CPU content history intact
    const auto next=f.native(2,8,8,0x80222222u);
    auto next_gpu=f.decoder.acquire(next);
    require(next_gpu->texture!=handle,"an encoded but unsubmitted reader retains its texels");
    std::array<std::uint32_t,64> seen{};
    f.gpu.read_buffer(readback.get(),256,seen.data(),f.gpu.submit(commands.get()));
    require(std::ranges::all_of(seen,[](auto pixel){return pixel==0x80446688u;}),
            "an older GPU command observes its complete original image");
    const auto third=f.native(3,8,8,0x80654321u);
    const auto before=allocations;
    auto recycled=f.decoder.acquire(third);
    require(recycled->texture==handle && before==allocations,
            "expired source and retired submission transfer the matching physical allocation");
    expect(f.gpu,recycled->texture,0x80654321u);
    expect(f.gpu,next_gpu->texture,0x80222222u);
}

void republished_source_keeps_warm_storage() {
    Fixture f;
    constexpr unsigned color=0x80554433u;
    auto first=f.native(1,8,8,color);
    const auto handle=f.decoder.acquire(first)->texture;
    expect(f.gpu,handle,color);
    first={};
    f.images.release({1});
    auto new_source=f.native(2,8,8,color);
    require(f.decoder.acquire(new_source)->texture==handle,"history hit reuses the warm texture");
    auto alias=f.native(3,8,8,color);
    new_source={};
    f.images.release({2});
    const auto competing=f.decoder.acquire(f.native(4,8,8,0x80654321u));
    require(competing->texture!=handle && f.decoder.acquire(alias)->texture==handle,
            "a live alias protects the republished revision from competing admissions");
    expect(f.gpu,handle,color);
}

void lower_mip_retirement() {
    Fixture f;
    auto view=f.native(1,8,8,0x80010101u);
    view.levels=2;
    view.images[1]=f.native(2,4,4,0x80020202u).images[0];
    const auto handle=f.decoder.acquire(view)->texture;
    expect(f.gpu,handle,0x80010101u);
    view.images[1]=f.native(2,4,4,0x80030303u).images[0];
    const auto before=allocations;
    auto replacement=f.decoder.acquire(view);
    require(replacement->texture==handle && allocations==before,
            "replacing only a retired lower mip can reuse the whole allocation");
    require(pixels(f.gpu,handle,1)==std::vector<std::uint32_t>(16,0x80030303u),
            "the new lower mip reaches the GPU");
}

void same_layout_retirement() {
    Fixture f;
    constexpr unsigned count=24;
    std::array<source::Texture,count> sources;
    std::array<std::shared_ptr<hw::DecodedTexture>,count> values;
    for(unsigned i=0;i<count;++i) {
        sources[i]=f.native(1+i,8,8,0x80400000u+i);
        values[i]=f.decoder.acquire(sources[i]);
    }
    expect(f.gpu,values[0]->texture,0x80400000u); // complete every admission upload
    // Keep CPU history populated as it is during gameplay. Each replacement
    // displaces just its own source in the registry.
    const auto before=allocations;
    for(unsigned i=0;i<count;++i) {
        const auto texture=values[i]->texture;
        values[i].reset();
        sources[i]={};
        sources[i]=f.native(1+i,8,8,0x80500000u+i);
        values[i]=f.decoder.acquire(sources[i]);
        require(values[i]->texture==texture && allocations==before,
                "the only retired compatible allocation is found among all held revisions");
    }
    for(unsigned i=0;i<count;++i)expect(f.gpu,values[i]->texture,0x80500000u+i);
}

void replacement_leases() {
    Fixture f;
    const auto image=f.replacement(8,8,0x80abcde0u);
    auto retained=f.decoder.acquire_replacement(image,false);
    const auto handle=retained->texture;
    f.native_pressure();
    const auto before=allocations;
    require(f.decoder.acquire_replacement(image,false)->texture==handle,
            "a live replacement is reused after native cache pressure");
    require(allocations==before,"a retained replacement is not allocated again");
    expect(f.gpu,handle,0x80abcde0u);
    require(f.decoder.cache_usage().bytes>=retained->bytes,
            "live replacement leases remain part of the decoded memory usage");
    // Let admission reclaim storage after the consumer releases its lease.
    retained.reset();
    f.native_pressure();
    require(f.decoder.cache_usage().bytes<=(96ull<<20),
            "expired leases do not reserve decoded memory forever");
    const auto reacquired=f.decoder.acquire_replacement(image,false);
    expect(f.gpu,reacquired->texture,0x80abcde0u);
}

void oversized(bool replacement) {
    Fixture f;
    const auto small=f.native(1,8,8,0x80a1b2c3u);
    const auto small_handle=f.decoder.acquire(small)->texture;
    const auto before_large=allocations;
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
    require(allocations==before_large+1,"oversized resource receives a single allocation");
    const auto before=allocations;
    require(f.decoder.acquire(small)->texture==small_handle,
            "an oversized resource does not evict an unrelated small resident image");
    auto same=replacement ? f.decoder.acquire_replacement(hd,false) : f.decoder.acquire(native);
    require(same->texture==large->texture,"an oversized live result retains its reusable identity");
    require(allocations==before,"both small and oversized live results reuse their allocations");
    expect(f.gpu,small_handle,0x80a1b2c3u);expect(f.gpu,large->texture,0x80765432u);
    require(f.decoder.cache_usage().bytes==large->bytes+8*8*4,
            "oversized live storage is counted even when it is not retained by the cache");
    const std::weak_ptr<hw::DecodedTexture> retired=large;
    same.reset();large.reset();
    require(retired.expired(),"oversized storage is released with its last consumer");
    require(f.decoder.cache_usage().bytes==8*8*4,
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
    const auto before=allocations;
    require(f.decoder.acquire(texture)==retained && allocations==before,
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

    auto bc3 = std::make_shared<at1::hd::Image>();
    bc3->width = 7;
    bc3->height = 5;
    bc3->format = 3;
    bc3->blocks = std::vector<std::uint32_t>{
        0x68880080, 0xfac688fa, 0xf80007e0, 0xe4e4e4e4, 0x11007f80, 0x99887766, 0x1ffff800, 0xe41b1be4,
        0xff7610f0, 0x8976ff54, 0x07e0f800, 0x12345678, 0x1234767f, 0x558899aa, 0xe000f800, 0x89abcdef};
    std::vector<std::uint32_t> expected;
    for (unsigned y = 0; y < bc3->height; ++y) for (unsigned x = 0; x < bc3->width; ++x)
        expected.push_back(at1::hd::decode_texel(*bc3, x, y));
    const auto exact = f.decoder.acquire_replacement(bc3, true);
    require(pixels(f.gpu, exact->texture) == expected && exact->alpha == hw::pc_material::alpha_range(expected),
            "exact-alpha BC3 upload changed edge pixels or material opacity");
}

using namespace source;
static std::vector<std::uint8_t> words(std::span<const std::uint32_t> input, unsigned bytes = 4) {
    std::vector<std::uint8_t> result;
    for (auto value : input) for (unsigned byte = 0; byte < bytes; ++byte)
        result.push_back(static_cast<std::uint8_t>(value >> (byte * 8)));
    return result;
}

static void shared_palette_retirement() {
    Fixture f;
    std::array<Texture,2> views;
    for(unsigned i=0;i<views.size();++i) {
        views[i].width=views[i].height=8;
        views[i].images[0]=f.images.upload({i+1},{8,8,0x13},std::vector<std::uint8_t>(64,i));
    }
    std::array<std::uint32_t,512> colors{};
    colors[0]=0x80010203;colors[1]=0x80040506;
    const auto old_colors=colors;
    std::bitset<512> valid;valid.set(0);valid.set(1);
    auto alias=f.images.intern_palette(colors,valid);
    const auto revision=alias->revision;
    for(auto &view:views)view.palette=f.images.intern_palette(colors,valid);
    auto old_draw=f.decoder.acquire(views[0]);
    const auto old_handle=old_draw->texture;
    const auto free_handle=f.decoder.acquire(views[1])->texture;
    expect(f.gpu,old_handle,colors[0]);
    expect(f.gpu,free_handle,colors[1]);

    colors[0]=0x80112233;colors[1]=0x80445566;
    for(auto &view:views)view.palette=f.images.intern_palette(colors,valid);
    const auto before=allocations;
    auto first=f.decoder.acquire(views[0]);
    require(allocations==before+1,"a live source palette alias lost its GPU storage");
    alias.reset();
    auto second=f.decoder.acquire(views[1]);
    require(allocations==before+1 && second->texture==free_handle,
            "two resident decodes kept each other's retired source palette alive");
    expect(f.gpu,old_handle,old_colors[0]);
    expect(f.gpu,first->texture,colors[0]);
    expect(f.gpu,second->texture,colors[1]);

    views[0].palette=f.images.intern_palette(old_colors,valid);
    require(views[0].palette->revision==revision && f.decoder.acquire(views[0])==old_draw,
            "republishing identical colors lost the warm palette or decoded texture");
    old_draw.reset();
    const auto competing=f.decoder.acquire(f.native(90,8,8,0x80998877u));
    require(allocations==before+2 && competing->texture!=old_handle,
            "republished palette handle did not protect its active source");
    expect(f.gpu,old_handle,old_colors[0]);
}

static void decoder_reuse() {
    Fixture f;
    auto &decoder=f.decoder;
    Registry owner;
    std::array<std::uint8_t,1> indices{0};
    std::array<std::uint8_t,4> colors{7,0,0,128};
    const auto indexed=owner.upload({1,0,0},{1,1,0x13},indices);
    const auto make=[&] {
        auto image=owner.upload({2,0,0},{1,1,0},colors);
        Texture view;
        view.width=view.height=1;
        view.images[0]=indexed;
        view.palette=owner.load_palette({},*image,{0,1,0,0,PaletteOrder::linear});
        return decoder.acquire(view);
    };
    const auto first=make();
    const auto allocated=allocations;
    require(make()==first && allocations==allocated, "unchanged palette triggered decode/upload after view was released");
    colors[0]=9;
    auto changed=make();
    require(changed!=first && allocations>allocated, "changed palette reused stale pixels");
    require(pixels(f.gpu,first->texture).front()==0x80000007u &&
          pixels(f.gpu,changed->texture).front()==0x80000009u,
          "changing the palette mutated a recorded image or decoded the wrong pixels");
    colors[0]=7;
    require(make()==first, "repeated palette contents did not reuse the original decode");
    const auto changed_handle=changed->texture;
    changed.reset();
    colors[0]=17;
    const auto before=allocations;
    const auto later=make();
    require(later->texture==changed_handle && allocations==before,
            "changing only an unreferenced CLUT can recycle the retired sampled image");
    require(pixels(f.gpu,later->texture).front()==0x80000011u &&
            pixels(f.gpu,first->texture).front()==0x80000007u,
            "CLUT retirement preserves the earlier draw and uploads the latest colors");
}

// A movie/texture revision can be replaced while its old draw remains alive.
// Exercise both directly uploadable rows and shapes that must be repacked.
static void direct_upload() {
    Fixture f;
    auto &decoder=f.decoder;
    require(!at1VkUploadTexture(nullptr,nullptr,nullptr,0,nullptr,nullptr) &&
            !at1VkUploadRgba8MipChain(nullptr,nullptr,0,nullptr) &&
            !at1VkUploadRgba8MipChain(f.gpu.device.get(),nullptr,0,nullptr),
            "missing upload handles are rejected before reading source memory");
    for(auto format:{0u,0x30u}) {
        Registry owner;
        const std::array<std::uint32_t,9> texels{
            0x018a2301,0x10203040,0x7fabcdef,0xb0ffffff,0x80000000,0xdeddbbcc,
            0x00010203,0xfffffffa,0x10203141};
        // Misaligned transfer start plus trailing DMA padding.
        auto payload=words(texels);
        payload.insert(payload.begin(),0xf3);payload.push_back(0xf4);
        const auto src=std::span(payload).subspan(1);
        Texture t;
        t.images[0]=owner.upload({7},{3,3,format},src);
        t.width=3;t.height=2;
        const auto old=decoder.acquire(t);
        const auto mip=pixels(f.gpu,old->texture);
        require(std::equal(mip.begin(),mip.end(),texels.begin(),texels.begin()+6) &&
              old->alpha.minimum==1 && old->alpha.maximum==0xde,"direct prefix used padding or hidden rows");
        // Padded level 0 and unpadded level 1 in the same submission.
        t.levels=2;t.width=t.height=3;
        const std::array<std::uint32_t,4> lower{0x0f244887,0x11223344,0x104172bc,0xc0ad23f4};
        t.images[1]=owner.upload({8},{2,2,format},words(lower));
        const auto whole=decoder.acquire(t);
        const std::vector<std::uint32_t> padded{
            texels[0],texels[1],texels[2],texels[2],texels[3],texels[4],texels[5],texels[5],
            texels[6],texels[7],texels[8],texels[8],texels[6],texels[7],texels[8],texels[8]};
        require(pixels(f.gpu,whole->texture)==padded && std::ranges::equal(pixels(f.gpu,whole->texture,1),lower),
              "mixed mip chain lost padding or crossed a backing allocation");
        const std::array<std::uint32_t,16> different{};
        At1VkRgba8MipData chain[]{{different.data(),different.size()},{lower.data(),lower.size()-1}};
        require(!at1VkUploadRgba8MipChain(f.gpu.device.get(),whole->texture,2,chain) &&
                pixels(f.gpu,whole->texture)==padded &&
                std::ranges::equal(pixels(f.gpu,whole->texture,1),lower),
                "invalid final mip must leave all published levels intact");
        t.levels=1;t.width=2;t.height=3;
        const auto crop=decoder.acquire(t);
        require(pixels(f.gpu,crop->texture)==std::vector<std::uint32_t>{
              texels[0],texels[1],texels[3],texels[4],texels[6],texels[7]},"horizontal crop lost its source stride");
        const auto before=owner.snapshot();
        t.levels=1;t.width=3;t.height=2;
        payload[1]^=0xff;
        t.images[0]=owner.upload({7},{3,3,format},src);
        require(pixels(f.gpu,decoder.acquire(t)->texture)[0]==(texels[0]^0xffu) && pixels(f.gpu,old->texture).front()==texels[0],
              "published draw changed when the source was replaced");
        owner.restore(before);
        t.images[0]=owner.find({7});
        require(pixels(f.gpu,decoder.acquire(t)->texture)==mip,"restored source bytes differ from held draw");
    }
}

static void decoder_eviction() {
    Fixture f;
    auto &decoder=f.decoder;
    constexpr unsigned size=1024;
    Registry owner;
    std::vector<std::uint8_t> indices(size*size,0);
    const auto indexed=owner.upload({1,0,0},{size,size,0x13},indices);
    const auto view=[&](unsigned color) {
        Texture t;
        t.images[0]=indexed;t.width=t.height=size;
        std::array<std::uint32_t,512> entries{};
        entries[0]=color;
        std::bitset<512> covered;covered.set(0);
        t.palette=owner.intern_palette(entries,covered);
        return decoder.acquire(t);
    };
    const auto first=view(0);
    constexpr std::uint64_t budget=96ull<<20;
    const auto capacity=budget/first->bytes;
    for(unsigned n=1;n<capacity;++n)view(n);
    require(view(0)==first,"warming the oldest still-cached texture missed");
    const auto before=decoder.cache_usage();
    view(capacity);
    require(decoder.cache_usage().bytes<=budget,"cache exceeds its byte budget after eviction");
    require(decoder.cache_usage().budget_evictions>before.budget_evictions,
          "additional sampled image did not release an unused cached texture");
    require(view(0)==first,"recent use did not protect the texture from eviction");
    const auto count=allocations;
    view(1);
    require(allocations>count,"least-recently-used texture remained cached");
}


}

int main(int argc,char **argv) {
    if(argc!=2)return 2;
    const std::string_view test=argv[1];
    if(test=="native-leases")native_leases();
    else if(test=="retired-storage"){retired_sampled_storage();same_layout_retirement();
        republished_source_keeps_warm_storage();lower_mip_retirement();}
    else if(test=="replacement-leases")replacement_leases();
    else if(test=="oversized-native")oversized(false);
    else if(test=="oversized-replacement")oversized(true);
    else if(test=="alpha-bounds")alpha_bounds();
    else if(test=="shared-palette")shared_palette_retirement();
    else if(test=="decoder-reuse")decoder_reuse();
    else if(test=="direct-upload")direct_upload();
    else if(test=="decoder-eviction")decoder_eviction();
    else return 2;
    std::printf("PASS %s\n",argv[1]);
}
