// Sampled image admission, eviction and immutable revisions on native Vulkan.
#include "../../vulkan_offscreen.hpp"
#include "native_texture_cache.hpp"
#include "at1_hd_textures.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string_view>

// Measure work at the real Vulkan API boundary, not cache entries or handles.
static std::uint64_t allocation_calls{}, uploaded_bytes{};
static std::uint64_t release_calls{};
static bool fail_allocation{},fail_upload{};
static bool fail_texture_upload{},fail_mip_upload{},fail_buffer_promotion{};
// The decoder must produce the same integer pixels on devices without BC.
static bool disable_bc{},disable_af{},disable_mips{};
extern "C" At1VkSampler __real_at1VkDeviceCreateSampler(At1VkDevice,const At1VkSamplerDescriptor *);
extern "C" At1VkSampler __wrap_at1VkDeviceCreateSampler(At1VkDevice device,const At1VkSamplerDescriptor *desc) {
    if(disable_mips && desc && desc->mipmapFilter==At1VkMipmapFilterMode_Linear)return nullptr;
    return __real_at1VkDeviceCreateSampler(device,desc);
}
extern "C" At1VkBool __real_at1VkDeviceHasFeature(At1VkDevice,At1VkFeatureName);
extern "C" At1VkBool __wrap_at1VkDeviceHasFeature(At1VkDevice device,At1VkFeatureName feature) {
    if(disable_af && feature==At1VkFeatureName_SamplerAnisotropy)return false;
    if(disable_bc && feature==At1VkFeatureName_TextureCompressionBC)return false;
    return __real_at1VkDeviceHasFeature(device,feature);
}
extern "C" At1VkBool __real_at1VkUploadTexture(At1VkDevice, const At1VkTexelCopyTextureInfo*,
    const void*, size_t, const At1VkTexelCopyBufferLayout*, const At1VkExtent3D*);
extern "C" At1VkBool __wrap_at1VkUploadTexture(At1VkDevice device, const At1VkTexelCopyTextureInfo *dst,
    const void *data, size_t size, const At1VkTexelCopyBufferLayout *layout, const At1VkExtent3D *extent) {
    if(std::exchange(fail_texture_upload,false))return false;
    const auto ok=__real_at1VkUploadTexture(device,dst,data,size,layout,extent);
    if(ok) uploaded_bytes += size;
    return ok;
}
extern "C" At1VkBool __real_at1VkUploadRgba8MipChain(At1VkDevice, At1VkTexture, uint32_t, const At1VkRgba8MipData*);
extern "C" At1VkBool __wrap_at1VkUploadRgba8MipChain(At1VkDevice device, At1VkTexture texture,
    uint32_t count, const At1VkRgba8MipData *mips) {
    if(std::exchange(fail_upload,false))return false;
    if(std::exchange(fail_mip_upload,false))return false;
    const auto ok=__real_at1VkUploadRgba8MipChain(device,texture,count,mips);
    if(ok) for(uint32_t i=0;i<count;++i) uploaded_bytes += mips[i].wordCount*sizeof(uint32_t);
    return ok;
}
extern "C" At1VkBool __real_at1VkUploadTextureFromBuffer(At1VkDevice,const At1VkTexelCopyTextureInfo*,
    At1VkBuffer,const At1VkTexelCopyBufferLayout*,const At1VkExtent3D*);
extern "C" At1VkBool __wrap_at1VkUploadTextureFromBuffer(At1VkDevice device,const At1VkTexelCopyTextureInfo *dst,
    At1VkBuffer source,const At1VkTexelCopyBufferLayout *layout,const At1VkExtent3D *extent) {
    if(std::exchange(fail_buffer_promotion,false))return false;
    return __real_at1VkUploadTextureFromBuffer(device,dst,source,layout,extent);
}

// Give the diagnostic readback transfer access to the actual sampled allocation.
extern "C" At1VkTexture __real_at1VkDeviceCreateTexture(At1VkDevice,const At1VkTextureDescriptor*);
extern "C" At1VkTexture __wrap_at1VkDeviceCreateTexture(At1VkDevice device,const At1VkTextureDescriptor *input) {
    auto desc=*input;
    desc.usage |= At1VkTextureUsage_CopySrc;
    ++allocation_calls;
    if(std::exchange(fail_allocation,false))return nullptr;
    return __real_at1VkDeviceCreateTexture(device,&desc);
}
extern "C" void __real_at1VkTextureRelease(At1VkTexture);
extern "C" void __wrap_at1VkTextureRelease(At1VkTexture texture) {
    ++release_calls;
    __real_at1VkTextureRelease(texture);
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
    enum class Filtering { automatic,level_zero };
    explicit Fixture(Filtering profile=Filtering::automatic) {
        disable_mips=profile==Filtering::level_zero;
        require(decoder.init(gpu.device.get()),"initialize decoder");
        disable_mips=false;
    }
    // End each ordinary test consumer explicitly. Cancellation cases own
    // their recording directly so they can abandon it before submission.
    template<class Record> auto submit(Record record) {
        Encoder commands(at1VkBeginEncoding(gpu.device.get()));
        auto result=record(commands.get());
        const auto ticket=gpu.submit(commands.get());
        require(at1VkDevicePoll(gpu.device.get(),true,&ticket),"complete sampled image submission");
        return result;
    }
    auto sample(const source::Texture &texture) {
        return submit([&](auto encoder){return decoder.acquire(texture,encoder);});
    }
    auto sample_replacement(const std::shared_ptr<const at1::image::Data> &image,bool exact) {
        return submit([&](auto encoder){return decoder.acquire_replacement(image,exact,encoder);});
    }
    auto sample_rgb(unsigned width,unsigned height,const at1::hd::BlockPayload &pixels) {
        return submit([&](auto encoder){return decoder.acquire_rgb_surface(width,height,pixels,encoder);});
    }
    auto upload(const std::shared_ptr<hw::DecodedTexture> &value) {
        return submit([&](auto encoder){return decoder.image(value,encoder);});
    }
    source::Texture native(std::uint64_t object,unsigned width,unsigned height,std::uint32_t color) {
        const std::vector<std::uint32_t> pixels(std::size_t(width)*height,color);
        source::Texture texture;
        texture.width=width;texture.height=height;
        texture.images[0]=images.upload({object},{width,height,0},
            {reinterpret_cast<const std::uint8_t*>(pixels.data()),pixels.size()*4});
        require(bool(texture.images[0]),"native source publication");
        return texture;
    }
    source::Texture indexed(std::uint64_t object,unsigned width,unsigned height,unsigned salt,
                            const std::shared_ptr<const source::Palette> &palette) {
        std::vector<std::uint8_t> indices(std::size_t(width)*height);
        for(std::size_t i=0;i<indices.size();++i)indices[i]=std::uint8_t((i*37)^salt);
        source::Texture texture;
        texture.width=width;texture.height=height;texture.palette=palette;
        texture.images[0]=images.upload({object},{width,height,0x13},indices);
        return texture;
    }
    auto palette(unsigned salt=0) {
        std::array<std::uint32_t,256> entries{};
        for(unsigned i=0;i<entries.size();++i)entries[i]=((i%3 ? 128u : 0u)<<24)|((i*0x10203u+salt)&0xffffffu);
        std::bitset<256> valid;valid.set();
        return images.intern_palette(entries,valid);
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
        std::array<std::shared_ptr<hw::DecodedTexture>,7> draws;
        for(unsigned i=0;i<draws.size();++i) {
            auto texture=native(100+i,2048,2048,0x80000000u+i);
            draws[i]=sample(texture);
            images.release({100+i});
        }
    }
    void replacement_pressure() {
        std::array<std::shared_ptr<hw::DecodedTexture>,7> draws;
        for(unsigned i=0;i<draws.size();++i)
            draws[i]=sample_replacement(replacement(2048,2048,0x80010000u+i),false);
    }
};

void generated_mips() {
    Fixture f;
    // The last texel belongs to a 3x3 box, the first to a 2x3 box.
    std::vector<std::uint32_t> input(15);
    input.front()=0x6030180cu;
    input.back()=0x905a2d09u;
    source::Texture view;
    view.width=5;view.height=3;
    view.images[0]=f.images.upload({1},{5,3,0},{reinterpret_cast<const std::uint8_t *>(input.data()),60});
    auto recipe=f.decoder.prepare(view);
    require(!recipe->texture && uploaded_bytes==0,"mip generation waits for a sampled image");
    const auto texture=f.upload(recipe);
    require(at1VkTextureGetMipLevelCount(texture)==3 && uploaded_bytes==72 && recipe->bytes==72,
            "all odd-sized RGBA levels must be resident and charged");
    require(pixels(f.gpu,texture)==input &&
            pixels(f.gpu,texture,1)==std::vector<std::uint32_t>{0x10080402u,0x100a0501u} &&
            pixels(f.gpu,texture,2)==std::vector<std::uint32_t>{0x10090502u},
            "odd borders and rounded RGBA bytes survive every mip");
    auto replacement=f.replacement(5,3,0);
    replacement->blocks=input;
    auto buffer=f.sample_rgb(5,3,replacement->blocks);
    const auto before=uploaded_bytes;
    auto sampled=f.sample_replacement(replacement,false);
    require(sampled==buffer && !sampled->rgb_words && sampled->texture &&
            sampled->bytes==72 && uploaded_bytes==before+12 &&
            pixels(f.gpu,sampled->texture)==input &&
            pixels(f.gpu,sampled->texture,2)==pixels(f.gpu,texture,2),
            "RGB promotion reuses the base, stages only lower mips and charges the full image");
    require(f.sample_rgb(5,3,replacement->blocks)==sampled && uploaded_bytes==before+12,
            "the promoted texture also serves later RGB consumers");
    auto authored=f.native(2,8,8,0x80553311);
    authored.levels=2;
    authored.images[1]=f.native(3,4,4,0x80446688).images[0];
    const auto saved=f.sample(authored);
    require(at1VkTextureGetMipLevelCount(saved->texture)==2 &&
            pixels(f.gpu,saved->texture,1)==std::vector<std::uint32_t>(16,0x80446688),
            "an authored lower mip remains byte exact without a generated suffix");
}

void retained_preparations() {
    Fixture f;
    auto colors=f.palette();
    std::array<source::Texture,64> inputs;
    std::array<std::uint64_t,64> identities{};
    for(unsigned i=0;i<inputs.size();++i)inputs[i]=f.indexed(i+1,16,16,i,colors);
    const auto uploads=uploaded_bytes,allocations=allocation_calls;
    for(bool hd:{false,true}) {
        bool refused=false;
        try {
            if(hd)f.decoder.acquire_replacement(f.replacement(4,4,0x80000000u),false,nullptr);
            else f.decoder.acquire(inputs[0],nullptr);
        } catch(const std::invalid_argument &) {refused=true;}
        require(refused && !f.decoder.preparation_work().recipes && !f.decoder.cache_usage().entries,
            "a missing recording consumer changed texture admission");
    }
    // Two frame handoffs establish repeated source/palette use. Each draw is
    // released before the next frame and none is sampled by a recorder.
    for(unsigned frame=0;frame<2;++frame)for(unsigned i=0;i<inputs.size();++i)
        identities[i]=f.decoder.prepare(inputs[i])->content_id;
    const auto before=f.decoder.preparation_work();
    for(unsigned frame=0;frame<32;++frame)for(unsigned i=0;i<inputs.size();++i) {
        const auto draw=f.decoder.prepare(inputs[i]);
        require(draw->content_id==identities[i] && draw->alpha==hw::pc_material::AlphaRange{0,128,true},
            "frame handoff reconstructed an identical native preparation");
    }
    const auto after=f.decoder.preparation_work();
    require(after.recipes==before.recipes && after.palette_programs==1 && after.palette_entries==256 &&
            after.scanned_texels==64*256 && after.expanded_texels==0 &&
            after.recipe_hits-before.recipe_hits==32*64 && after.retained_recipe_bytes<=(8u<<20),
        "warm frame preparation repeated source, palette or recipe work");
    require(uploaded_bytes==uploads && allocation_calls==allocations && f.decoder.cache_usage().bytes==0,
        "CPU recipe retention charged, allocated or uploaded sampled storage");
    // Retire alternating images while their neighbours stay live. The source
    // stream must reclaim those recipes without rebuilding the survivors.
    for(unsigned i=1;i<inputs.size();i+=2) {
        f.images.release({i+1});
        inputs[i]={};
    }
    for(unsigned i=0;i<64;++i)f.decoder.prepare(f.native(2000+i,1,1,0x80800000u+i));
    require(f.decoder.preparation_work().recipe_retirements>=inputs.size()/2,
        "retired source images stayed pinned between live neighbours");
    for(unsigned i=0;i<inputs.size();i+=2) {
        require(f.decoder.prepare(inputs[i])->content_id==identities[i],
            "reclaiming retired source images evicted a live neighbour");
        inputs[i+1]=f.indexed(i+2,16,16,i+1,colors);
        f.decoder.prepare(inputs[i+1]);
    }
    const auto retired=f.decoder.preparation_work().recipe_retirements;
    std::weak_ptr<const source::Palette> old_publication=colors;
    auto old_draw=f.decoder.prepare(inputs[0]);
    const auto original=*source::decode(*inputs[0].images[0],colors.get(),0,false,16,16);
    const auto replacement=f.palette(73);
    for(auto &input:inputs)input.palette=replacement;
    colors.reset();
    require(old_publication.expired(),"CPU recipes pinned obsolete logical palette publications");
    for(auto &input:inputs)f.decoder.prepare(input);
    for(unsigned i=0;i<32;++i)f.decoder.prepare(f.native(1000+i,1,1,0x80000000u+i));
    require(f.decoder.preparation_work().recipe_retirements-retired>=inputs.size(),
        "retired palette recipes outlived their bounded observation sweep");
    require(pixels(f.gpu,f.upload(old_draw))==original,
        "palette retirement changed the pixels of a retained unsampled draw");
    std::printf("prepared-frames: recipes=%llu palette_programs=%llu reused=%llu cpu_bytes=%llu\n",
        (unsigned long long)after.recipes,(unsigned long long)after.palette_programs,
        (unsigned long long)(after.recipe_hits-before.recipe_hits),(unsigned long long)after.retained_recipe_bytes);
}

void preparation_budget() {
    Fixture f;
    auto gpu_source=f.native(900,8,8,0x80554433u);
    std::weak_ptr<hw::DecodedTexture> gpu_owner=f.sample(gpu_source);
    const auto colors=f.palette();
    std::vector<source::Texture> inputs;
    std::weak_ptr<hw::DecodedTexture> evicted;
    std::shared_ptr<hw::DecodedTexture> live;
    const auto uploads=uploaded_bytes,allocations=allocation_calls;
    for(unsigned i=0;i<128;++i) {
        inputs.push_back(f.indexed(i+1,128,128,i,colors));
        auto value=f.decoder.prepare(inputs.back());
        f.decoder.prepare(inputs.back()); // an actual live recipe reuse admits it
        if(!i)evicted=value;
        if(i==1)live=value;
    }
    const auto work=f.decoder.preparation_work();
    require(work.recipe_evictions && work.retained_recipe_bytes<=(8u<<20) && evicted.expired(),
        "CPU recipe pressure failed to release its oldest cache-only owner");
    require(!gpu_owner.expired() && allocation_calls==allocations && uploaded_bytes==uploads,
        "CPU recipe pressure evicted or materialized GPU storage");
    const auto reference=*source::decode(*inputs[1].images[0],colors.get(),0,false,128,128);
    require(pixels(f.gpu,f.upload(live))==reference,
        "CPU eviction invalidated a still-required draw's source program");
    const auto before=f.decoder.preparation_work().retained_recipe_bytes;
    auto oversized=f.indexed(1000,2048,2048,7,colors);
    std::weak_ptr<hw::DecodedTexture> oversized_owner;
    {
        auto draw=f.decoder.prepare(oversized);oversized_owner=draw;
        f.decoder.prepare(oversized);
    }
    require(oversized_owner.expired() && f.decoder.preparation_work().retained_recipe_bytes==before,
        "oversized CPU recipe displaced the bounded warm working set");
}

void preparation_cancellation() {
    Fixture f;
    auto input=f.indexed(1,8,8,3,f.palette());
    const auto reference=*source::decode(*input.images[0],input.palette.get(),0,false,8,8);
    auto draw=f.decoder.prepare(input);
    f.decoder.prepare(input);
    std::weak_ptr<hw::DecodedTexture> canceled=draw;
    const auto uploaded=uploaded_bytes,released=release_calls;
    fail_allocation=true;
    bool threw=false;
    try {f.upload(draw);} catch(const std::runtime_error &) {threw=true;}
    require(threw && !draw->texture && f.decoder.preparation_work().retained_recipe_bytes==0 &&
            uploaded_bytes==uploaded && release_calls==released,
        "failed GPU allocation retained a CPU-owned promotion or released a nonexistent image");
    require(f.decoder.prepare(input)==draw && f.decoder.preparation_work().retained_recipe_bytes==0,
        "preparing a failed promotion readmitted expanded mip storage into CPU retention");
    draw.reset();
    require(canceled.expired(),"cancelled promotion remained pinned by CPU retention");
    draw=f.decoder.prepare(input);
    fail_upload=true;threw=false;
    try {f.upload(draw);} catch(const std::runtime_error &) {threw=true;}
    const auto expanded=f.decoder.preparation_work().expanded_texels;
    require(threw && !draw->texture && draw->upload && uploaded_bytes==uploaded &&
            release_calls==released+1 && f.decoder.preparation_work().retained_recipe_bytes==0,
        "failed upload leaked its allocated image or poisoned the prepared owner");
    require(f.decoder.prepare(input)==draw && f.decoder.preparation_work().retained_recipe_bytes==0,
        "a source lookup after failed upload reinstated CPU retention");
    require(pixels(f.gpu,f.upload(draw))==reference &&
            f.decoder.preparation_work().expanded_texels==expanded && uploaded_bytes==uploaded+340,
        "upload retry repeated expansion or changed retained source pixels");
    std::weak_ptr<hw::DecodedTexture> promoted=draw;
    draw.reset();input={};f.images.release({1});
    f.native_pressure();
    require(promoted.expired(),"promoted image survived GPU LRU eviction through CPU retention");
}

std::vector<std::uint32_t> sampled_pixels(Fixture &f,const std::shared_ptr<hw::DecodedTexture> &value,unsigned mip=0) {
    Encoder commands(at1VkBeginEncoding(f.gpu.device.get()));
    const auto image=f.decoder.image(value,commands.get());
    const auto width=std::max(1u,at1VkTextureGetWidth(image)>>mip);
    const auto height=std::max(1u,at1VkTextureGetHeight(image)>>mip);
    std::vector<std::uint32_t> result(std::size_t(width)*height);
    const auto output=f.gpu.buffer(result.size()*4,At1VkBufferUsage_CopyDst,nullptr,At1VkMemory_Readback);
    vulkan_test::copy_to_buffer(commands.get(),image,output.get(),{width,height,1},{0,width*4,height},
        At1VkTextureAspect_Undefined,{},mip);
    f.gpu.read_buffer(output.get(),result.size()*4,result.data(),f.gpu.submit(commands.get()));
    return result;
}

// The first visual recorder is discarded without submission. Its immutable
// image must remain usable by the ordinary source recorder after all authors
// and that private recording stream have gone away.
void cancelled_admission(unsigned kind) {
    Fixture f(kind==4 ? Fixture::Filtering::level_zero : Fixture::Filtering::automatic);
    constexpr std::uint32_t color=0x80446688u,lower=0x80a1b2c3u;
    std::shared_ptr<hw::DecodedTexture> value;
    unsigned levels=1;
    auto allocations=allocation_calls;
    if(kind==1) {
        auto old=f.native(1,8,8,0x80554433u);
        expect(f.gpu,f.sample(old)->texture,0x80554433u);
        old={};f.images.release({1});
        allocations=allocation_calls;
    }
    if(kind<3) {
        auto source=f.native(2,8,8,color);
        if(kind==2) {
            levels=source.levels=2;
            source.images[1]=f.native(3,4,4,lower).images[0];
        }
        value=f.decoder.prepare(source);
        source={};f.images.release({2});f.images.release({3});
    } else {
        auto source=f.replacement(8,8,color);
        value=f.decoder.prepare_replacement(source,false);
        if(kind>=4) {
            require(f.sample_rgb(8,8,source->blocks)==value && value->rgb_words,
                "RGB publication shares the pending sampled recipe");
        }
        source.reset();
    }
    const auto bytes=uploaded_bytes;
    {
        ::at1::vulkan::UploadStream visual(f.gpu.device.get());
        Encoder cancelled(at1VkBeginEncoding(f.gpu.device.get()));
        require(at1VkEncoderSealPendingUploads(cancelled.get()),"seal source uploads before private recording");
        auto recording=visual.record(cancelled.get());
        f.decoder.image(value,cancelled.get());
        require(value->texture && !value->upload && !value->rgb_words,
            "complete image admission owns its initialization after CPU recipe retirement");
        const auto unseen=f.gpu.buffer(256,At1VkBufferUsage_CopyDst,nullptr,At1VkMemory_Readback);
        vulkan_test::copy_to_buffer(cancelled.get(),value->texture,unseen.get(),{8,8,1},{0,32,8});
        if(kind==2 || kind==4) {
            recording.seal();
            const vulkan_test::Owned<At1VkCommandBuffer,at1VkCommandBufferRelease>
                abandoned(at1VkEncoderFinish(cancelled.get()));
            require(bool(abandoned),"finish the visual consumer before discarding its command buffer");
        }
        // Other cases abandon the open recorder. No case submits the consumer.
    }
    require(allocation_calls==allocations+(kind==1 ? 0 : 1),
        "cancellation preserves a single fresh or recycled sampled allocation");
    if(kind<3)require(uploaded_bytes==bytes+(levels==2 ? 320 : 340),
        "native initialization uploads each authored mip exactly once");
    if(kind==3)require(uploaded_bytes==bytes+340,"HD initialization uploads its full chain once");
    if(kind==5)require(uploaded_bytes==bytes+84 && value->bytes==340,
        "cancelled RGB promotion retains a full chain with one staged suffix");
    bool rejected=false;
    try {f.decoder.image(value,nullptr);} catch(const std::logic_error &) {rejected=true;}
    require(rejected,"a missing recorder cannot consume a pending initialization");
    if(kind==0) {
        f.decoder.reset();
        require(f.decoder.init(f.gpu.device.get()),"reinitialize decoder after releasing its staging stream");
    }
    const auto uploaded=uploaded_bytes,allocated=allocation_calls;
    require(sampled_pixels(f,value)==std::vector<std::uint32_t>(64,color),
        "ordinary source consumer executes the cancelled visual image initialization");
    if(kind==5)require(sampled_pixels(f,value,3)==std::vector<std::uint32_t>(1,color),
        "cancelled RGB promotion keeps its generated suffix after the source expires");
    if(levels==2)require(sampled_pixels(f,value,1)==std::vector<std::uint32_t>(16,lower),
        "cancelled visual image preserves every authored mip");
    require(sampled_pixels(f,value)==std::vector<std::uint32_t>(64,color) &&
            uploaded_bytes==uploaded && allocation_calls==allocated,
        "repeated source consumption neither reuploads nor reallocates the retained image");
}

void admission_retry(unsigned kind) {
    Fixture f(kind==3 ? Fixture::Filtering::automatic : Fixture::Filtering::level_zero);
    constexpr std::uint32_t color=0x80553311u;
    std::shared_ptr<hw::DecodedTexture> value;
    if(kind==0) {
        value=f.decoder.prepare(f.native(1,8,8,color));
        fail_mip_upload=true;
    } else {
        auto replacement=f.replacement(8,8,color);
        value=f.decoder.prepare_replacement(replacement,false);
        if(kind>=2) {
            require(f.sample_rgb(8,8,replacement->blocks)==value,"share RGB retry recipe");
            if(kind==2)fail_buffer_promotion=true;
            else fail_texture_upload=true;
        } else fail_texture_upload=true;
    }
    auto rgb=value->rgb_words;
    {
        ::at1::vulkan::UploadStream visual(f.gpu.device.get());
        Encoder cancelled(at1VkBeginEncoding(f.gpu.device.get()));
        require(at1VkEncoderSealPendingUploads(cancelled.get()),"seal source uploads before failed visual admission");
        auto recording=visual.record(cancelled.get());
        bool failed=false;
        try {f.decoder.image(value,cancelled.get());} catch(const std::runtime_error &) {failed=true;}
        require(failed && !value->texture && value->upload && value->rgb_words==rgb,
            "failed image admission retains its complete CPU or RGB recipe for retry");
        if(kind==3)require(f.decoder.cache_usage().bytes==256,
            "a failed mip upload keeps only the original RGB charge");
        f.decoder.image(value,cancelled.get());
    }
    if(kind==3)require(f.decoder.cache_usage().bytes==340 &&
            sampled_pixels(f,value,3)==std::vector<std::uint32_t>(1,color),
            "retry replaces the RGB charge and initializes every mip");
    require(sampled_pixels(f,value)==std::vector<std::uint32_t>(64,color),
        "retry publishes the original immutable pixels across cancelled recording ownership");
}

void deferred_sampling() {
    Fixture f(Fixture::Filtering::level_zero);
    constexpr auto color=0x80446688u;
    const auto uploads=uploaded_bytes,allocations=allocation_calls;
    auto view=f.native(1,8,8,color);
    for(unsigned i=2;i<66;++i) {
        const auto discarded=f.decoder.prepare(f.native(i,8,8,0x80112200u+i));
        require(discarded->alpha==hw::pc_material::AlphaRange::constant(128),
            "unpainted source already has its exact opacity");
        f.images.release({i});
        f.decoder.prepare_replacement(f.replacement(8,8,0x80654300u+i),false);
    }
    require(f.decoder.cache_usage().entries<=2,"a stream of unpainted revisions retires its weak keys");
    const auto retained=f.decoder.prepare(view);
    require(f.decoder.prepare(view)==retained,"retained draws share classified source pixels");
    const auto content=retained->content_id;
    f.images.release({1});
    view={};
    auto replacement=f.replacement(8,8,color);
    const auto held_replacement=f.decoder.prepare_replacement(replacement,false);
    replacement.reset();
    require(uploaded_bytes==uploads && allocation_calls==allocations,
        "source-only retention cannot allocate or upload a sampled image");
    expect(f.gpu,f.upload(retained),color);
    const auto first=f.upload(retained);
    require(first==retained->texture && retained->content_id==content &&
            uploaded_bytes==uploads+256 && allocation_calls==allocations+1,
        "only first paint uploads the original pixels");
    expect(f.gpu,f.upload(held_replacement),color);
    require(uploaded_bytes==uploads+512 && allocation_calls==allocations+2,
        "replacement paint consumes one immutable upload after its author is gone");

    const auto shared=f.replacement(8,8,0x80654321u);
    const auto planned=f.decoder.prepare_replacement(shared,false);
    const auto rgb=f.sample_rgb(8,8,shared->blocks);
    require(rgb==planned && rgb->rgb_words && !rgb->texture && allocation_calls==allocations+2,
        "an RGB consumer reuses pending immutable words without allocating an image");
    expect(f.gpu,f.upload(planned),0x80654321u);
    require(!rgb->rgb_words && allocation_calls==allocations+3,
        "sampling promotes the shared buffer and preserves the retained draw");
}

void retained_texture_program() {
    Fixture f(Fixture::Filtering::level_zero);
    constexpr unsigned width=257,height=129;
    std::vector<std::uint8_t> indices(std::size_t(width)*height);
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
        indices[std::size_t(y)*width+x]=std::uint8_t((x/3+y*17)%256);
    source::Texture view;
    view.width=width-2;view.height=height-1;
    view.images[0]=f.images.upload({1},{width,height,0x13},indices);
    std::array<std::uint32_t,256> palette{};
    std::bitset<256> valid;valid.set();
    std::vector<std::shared_ptr<hw::DecodedTexture>> held;
    const auto uploads=uploaded_bytes,allocations=allocation_calls;
    for(unsigned revision=0;revision<96;++revision) {
        for(unsigned i=0;i<256;++i)
            palette[i]=((i%3 ? 128u : 0u)<<24)|((i*0x10203u+revision)&0xffffffu);
        view.palette=f.images.intern_palette(palette,valid);
        held.push_back(f.decoder.prepare(view));
        require(held.back()->alpha==hw::pc_material::AlphaRange{0,128,true},
            "unpainted indexed program must already classify exact palette opacity");
    }
    const auto before=f.decoder.preparation_work();
    // Every row supplies 85 consecutive indices, shifted by 17. Twelve
    // rows prove the entire byte palette; the other 116 need not be scanned.
    require(before.scanned_texels==std::uint64_t(view.width)*12 && before.programs==1 &&
            before.program_hits==95 && before.expanded_texels==0 && before.support_texels==0,
        "palette-only admissions expanded RGBA or rescanned the immutable index crop");
    require(uploaded_bytes==uploads && allocation_calls==allocations,
        "unpainted palette publications reached the GPU");
    const auto old=*source::decode(*view.images[0],view.palette.get(),0,false,view.width,view.height);
    const auto chosen=held.back();
    f.images.clear();view={};
    require(pixels(f.gpu,f.upload(chosen))==old,
        "first sample after source retirement changed the prepared palette or crop");
    const auto after=f.decoder.preparation_work();
    require(after.expanded_texels==old.size() && uploaded_bytes-uploads==old.size()*4 &&
            allocation_calls-allocations==1,
        "first real sample did not perform exactly one final RGBA expansion and upload");
    const auto unchanged=f.decoder.preparation_work();
    f.upload(chosen);
    require(f.decoder.preparation_work().expanded_texels==unchanged.expanded_texels &&
            uploaded_bytes-uploads==old.size()*4,"retained sample repeated expansion or upload");
    // A previous material remains independently usable after the latest
    // source publication and its cache working set have both been retired.
    const auto original=pixels(f.gpu,f.upload(held.front()));
    for(std::size_t i=0;i<original.size();++i)
        require((original[i]&0xff000000u)==(old[i]&0xff000000u) &&
                (original[i]&0xffffffu)==((old[i]-95u)&0xffffffu),
            "later palette publication rewrote a retained material program");
    std::printf("texture-program: publications=96 source_texels=%llu expanded_before_sample=0 expanded_after_sample=%llu upload_bytes=%llu\n",
        (unsigned long long)before.scanned_texels,(unsigned long long)after.expanded_texels,
        (unsigned long long)(after.expanded_texels*4));
}

void native_leases() {
    Fixture f;
    auto texture=f.native(1,8,8,0x80446688u);
    auto retained=f.sample(texture);
    const auto handle=retained->texture;
    f.replacement_pressure();
    const auto uploads=uploaded_bytes, allocations=allocation_calls;
    expect(f.gpu,f.sample(texture)->texture,0x80446688u);
    const auto alias=f.native(77,8,8,0x80446688u);
    expect(f.gpu,f.sample(alias)->texture,0x80446688u);
    require(uploaded_bytes==uploads && allocation_calls==allocations,
            "a live identical sampled image must not consume more GPU upload bytes or allocations");
    expect(f.gpu,handle,0x80446688u);

    const auto changed=f.native(1,8,8,0x80112233u);
    const auto next=f.sample(changed);
    expect(f.gpu,next->texture,0x80112233u);expect(f.gpu,handle,0x80446688u);
    f.images.release({1});
    expect(f.gpu,handle,0x80446688u);

    // Replacing a registry can repeat its first source ID and layout while
    // outstanding scenes still need the old immutable pixels.
    source::Registry new_registry;
    auto fresh=texture;
    const std::array<std::uint8_t,256> black{};
    fresh.images[0]=new_registry.upload({1},{8,8,0},black);
    expect(f.gpu,f.sample(fresh)->texture,0);
    expect(f.gpu,handle,0x80446688u);

    // Each direct CLUT publication must sample its own immutable colors.
    auto indexed=f.indexed(88,1,1,0,{});
    const auto direct=[&](unsigned color) {
        auto palette=std::make_shared<source::Palette>();
        palette->valid.set(0);
        palette->entries[0]=color;
        indexed.palette=palette;
        return f.sample(indexed);
    };
    const auto first=direct(0x80112233u);
    expect(f.gpu,direct(0x80445566u)->texture,0x80445566u);
    const auto unnumbered=direct(0x80778899u);
    std::weak_ptr<const source::Palette> retired=indexed.palette;
    expect(f.gpu,direct(0x80998877u)->texture,0x80998877u);
    require(retired.expired(),"texture cache retained a direct CLUT publication");
    expect(f.gpu,unnumbered->texture,0x80778899u);
    indexed.palette.reset();
    bool refused=false;
    try {f.decoder.prepare(indexed);} catch(const std::runtime_error &) {refused=true;}
    require(refused,"missing palette reused a cached indexed texture");
    expect(f.gpu,first->texture,0x80112233u);

    indexed.palette=f.palette(9);
    const auto original=f.sample(indexed);
    const auto expected=indexed.palette->entries[0];
    auto edited=std::make_shared<source::Palette>(*indexed.palette);
    edited->entries[0]=0x80556677u;
    indexed.palette=edited;
    expect(f.gpu,f.sample(indexed)->texture,0x80556677u);
    expect(f.gpu,original->texture,expected);
}

void retired_sampled_storage() {
    Fixture f;
    auto original=f.native(1,8,8,0x80446688u);
    auto pixels_owner=f.sample(original);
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
    auto next_gpu=f.sample(next);
    std::array<std::uint32_t,64> seen{};
    f.gpu.read_buffer(readback.get(),256,seen.data(),f.gpu.submit(commands.get()));
    require(std::ranges::all_of(seen,[](auto pixel){return pixel==0x80446688u;}),
            "an older GPU command observes its complete original image");
    const auto third=f.native(3,8,8,0x80654321u);
    const auto recycled=f.sample(third);
    expect(f.gpu,recycled->texture,0x80654321u);
    expect(f.gpu,next_gpu->texture,0x80222222u);
}

void republished_source_keeps_warm_storage() {
    Fixture f;
    constexpr unsigned color=0x80554433u;
    auto first=f.native(1,8,8,color);
    expect(f.gpu,f.sample(first)->texture,color);
    first={};
    f.images.release({1});
    auto new_source=f.native(2,8,8,color);
    const auto uploads=uploaded_bytes, allocations=allocation_calls;
    expect(f.gpu,f.sample(new_source)->texture,color);
    require(uploaded_bytes==uploads && allocation_calls==allocations,
            "republished identical bytes must not upload or allocate again");
    auto alias=f.native(3,8,8,color);
    new_source={};
    f.images.release({2});
    const auto competing=f.sample(f.native(4,8,8,0x80654321u));
    const auto before=uploaded_bytes;
    expect(f.gpu,f.sample(alias)->texture,color);
    require(uploaded_bytes==before,"live republished source alias lost its warm pixels");
    expect(f.gpu,competing->texture,0x80654321u);
}

void lower_mip_retirement() {
    Fixture f;
    auto view=f.native(1,8,8,0x80010101u);
    view.levels=2;
    view.images[1]=f.native(2,4,4,0x80020202u).images[0];
    {
        const auto first=f.sample(view);
        expect(f.gpu,first->texture,0x80010101u);
        require(pixels(f.gpu,first->texture,1)==std::vector<std::uint32_t>(16,0x80020202u),
                "the old lower mip reaches the GPU");
    }
    view.images[1]=f.native(2,4,4,0x80030303u).images[0];
    const auto before=allocation_calls;
    const auto replacement=f.sample(view);
    require(allocation_calls==before,"changing a retired compatible lower mip must not allocate another image");
    expect(f.gpu,replacement->texture,0x80010101u);
    require(pixels(f.gpu,replacement->texture,1)==std::vector<std::uint32_t>(16,0x80030303u),
            "the new lower mip reaches the GPU");
}

void same_layout_retirement() {
    Fixture f;
    constexpr unsigned count=24;
    std::array<source::Texture,count> sources;
    std::array<std::shared_ptr<hw::DecodedTexture>,count> values;
    for(unsigned i=0;i<count;++i) {
        sources[i]=f.native(1+i,8,8,0x80400000u+i);
        values[i]=f.sample(sources[i]);
    }
    expect(f.gpu,values[0]->texture,0x80400000u); // complete every admission upload
    // The registry still holds CPU history when the next revision arrives.
    const auto allocations=allocation_calls;
    for(unsigned i=0;i<count;++i) {
        expect(f.gpu,values[i]->texture,0x80400000u+i);
        values[i].reset();
        sources[i]={};
        sources[i]=f.native(1+i,8,8,0x80500000u+i);
        values[i]=f.sample(sources[i]);
    }
    for(unsigned i=0;i<count;++i)expect(f.gpu,values[i]->texture,0x80500000u+i);
    require(allocation_calls-allocations<=2,
            "revising a warm 24-image working set must not allocate once per revision");
}

void replacement_leases() {
    Fixture f;
    const auto image=f.replacement(8,8,0x80abcde0u);
    auto retained=f.sample_replacement(image,false);
    const auto handle=retained->texture;
    f.native_pressure();
    const auto uploads=uploaded_bytes, allocations=allocation_calls;
    expect(f.gpu,f.sample_replacement(image,false)->texture,0x80abcde0u);
    require(uploaded_bytes==uploads && allocation_calls==allocations,
            "repeated live replacement image must not be reuploaded or allocated");
    expect(f.gpu,handle,0x80abcde0u);
    // Let admission reclaim storage after the consumer releases its lease.
    retained.reset();
    f.native_pressure();
    require(f.decoder.cache_usage().bytes<=(96ull<<20),
            "expired leases do not reserve decoded memory forever");
    const auto reacquired=f.sample_replacement(image,false);
    expect(f.gpu,reacquired->texture,0x80abcde0u);
}

void oversized(bool replacement) {
    Fixture f;
    const auto small=f.native(1,8,8,0x80a1b2c3u);
    const auto retained=f.sample(small);
    std::shared_ptr<hw::DecodedTexture> large;
    std::shared_ptr<at1::hd::Image> hd;
    source::Texture native;
    if(replacement) {
        hd=f.replacement(8192,4096,0x80765432u);
        large=f.sample_replacement(hd,false);
    } else {
        native=f.native(2,8192,4096,0x80765432u);
        large=f.sample(native);
    }
    expect(f.gpu,large->texture,0x80765432u);
    const auto uploads=uploaded_bytes, allocations=allocation_calls;
    expect(f.gpu,f.sample(small)->texture,0x80a1b2c3u);
    {
        const auto repeated=replacement ? f.sample_replacement(hd,false) : f.sample(native);
        expect(f.gpu,repeated->texture,0x80765432u);
        require(uploaded_bytes==uploads && allocation_calls==allocations,
                "live oversized and small images must not create another copy");
    }
    expect(f.gpu,retained->texture,0x80a1b2c3u);
    large.reset();
    require(f.decoder.cache_usage().bytes<=(96ull<<20),
            "releasing the oversized image leaves the cache within its memory budget");
}

void alpha_bounds() {
    Fixture f;
    auto texture=f.native(1,2,2,0x40112233u);
    const std::uint32_t mip=0xc0445566u;
    texture.levels=2;
    texture.images[1]=f.images.upload({2},{1,1,0},
        {reinterpret_cast<const std::uint8_t*>(&mip),sizeof mip});
    const auto retained=f.sample(texture);
    require(retained->alpha==hw::pc_material::AlphaRange{64,192,true},
            "opacity bound must include a brighter authored mip");
    require(pixels(f.gpu,f.sample(texture)->texture,1)==std::vector<std::uint32_t>{mip},
            "requesting the same image preserves the uploaded mip");

    const std::uint32_t changed_mip=0x80445566u;
    texture.images[1]=f.images.upload({2},{1,1,0},
        {reinterpret_cast<const std::uint8_t*>(&changed_mip),sizeof changed_mip});
    const auto changed=f.sample(texture);
    require(changed->alpha==hw::pc_material::AlphaRange{64,128,true},
            "new mip contents must publish a new opacity proof");
    require(retained->alpha==hw::pc_material::AlphaRange{64,192,true},
            "retained interpolation input lost its original opacity proof");

    const std::array<std::uint8_t,4> indices{0,1,0,1};
    source::Texture indexed;
    indexed.width=indexed.height=2;
    indexed.images[0]=f.images.upload({3},{2,2,0x13},indices);
    std::array<std::uint32_t,256> palette{};
    std::bitset<256> valid;valid.set(0);valid.set(1);
    palette[0]=0x00445566u;palette[1]=0x80445566u;
    indexed.palette=f.images.intern_palette(palette,valid);
    const auto old_palette=f.sample(indexed);
    require(old_palette->alpha==hw::pc_material::AlphaRange{0,128,true},
            "indexed opacity must use its selected immutable palette");
    palette[1]=0xe0445566u;
    indexed.palette=f.images.intern_palette(palette,valid);
    const auto new_palette=f.sample(indexed);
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
    const auto texa=f.sample(rgb5);
    require(texa->alpha==hw::pc_material::AlphaRange{64,192,true},
            "CT16 opacity proof uses both expanded TEXA values");
    rgb5.aem=true;
    const auto aem=f.sample(rgb5);
    require(aem!=texa && aem->alpha==hw::pc_material::AlphaRange{0,192,true} &&
            texa->alpha==hw::pc_material::AlphaRange{64,192,true},
            "AEM black transparency changes only the new sampled lease");

    const auto hd=f.replacement(2,2,0x60445566u);
    require(f.sample_replacement(hd,false)->alpha==hw::pc_material::AlphaRange::constant(96),
            "uncompressed replacement opacity should be proved with its upload");

    for (unsigned selector=0;selector<8;++selector) {
        auto image=std::make_shared<at1::hd::Image>();
        image->width=image->height=4;
        image->format=3;
        std::uint64_t bits=selector%2 ? 0x1040 : 0x4010;
        for (unsigned pixel=0;pixel<16;++pixel) bits|=std::uint64_t(selector)<<(16+3*pixel);
        image->blocks=std::vector<std::uint32_t>{unsigned(bits),unsigned(bits>>32),0xf80007e0,0};
        const auto color=at1::hd::decode_texel(*image,0,0);
        const auto sampled=f.sample_replacement(image,true);
        require(sampled->alpha==hw::pc_material::AlphaRange::constant(color>>24),
                "uniform BC3 selector proof differs from texel alpha");
        expect(f.gpu,sampled->texture,color);
    }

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
    const auto exact = f.decoder.prepare_replacement(bc3, true);
    require(exact->alpha == hw::pc_material::alpha_range(expected) && !exact->texture &&
            exact->upload && exact->upload->levels[0].words.data() == bc3->blocks.data(),
            "a culled BC3 material must classify odd edges without allocating expanded pixels");
    bc3.reset();
    fail_mip_upload=true;
    {
        Encoder commands(at1VkBeginEncoding(f.gpu.device.get()));
        bool failed=false;
        try { f.decoder.image(exact,commands.get()); } catch(const std::runtime_error &) { failed=true; }
        require(failed && !exact->texture,"first BC3 upload must report the injected failure");
    }
    require(pixels(f.gpu,f.upload(exact)) == expected,
            "BC3 retry must reuse exact decoded pixels after the source has retired");
}

void bc_admission() {
    Fixture f(Fixture::Filtering::level_zero);
    const bool native_bc=at1VkDeviceHasFeature(f.gpu.device.get(),At1VkFeatureName_TextureCompressionBC);
    const std::array formats{At1VkTextureFormat_BC1RGBAUnorm,At1VkTextureFormat_BC2RGBAUnorm,
                             At1VkTextureFormat_BC3RGBAUnorm};
    for(unsigned format=1;format<=3;++format) {
        auto image=std::make_shared<at1::hd::Image>();
        image->width=3;image->height=4;image->format=format;
        // BC1 transparent selector, explicit BC2 nibbles and all BC3 selectors near PABE's 128.
        std::vector<std::uint32_t> block;
        if(format!=1)block={0x88887f80,0xfac688fa};
        block.insert(block.end(),{0xffff0000,0xe4e4e4e4});
        image->blocks=std::move(block);
        const auto ordinary=f.sample_replacement(image,false);
        require(at1VkTextureGetFormat(ordinary->texture)==(native_bc ? formats[format-1] : At1VkTextureFormat_RGBA8Unorm),
                "ordinary material uses supported sampled format");
        const auto gated=f.sample_replacement(image,true);
        if(native_bc && format!=3)require(gated==ordinary,"BC1 and BC2 alpha are exact in hardware");
        else {
            if(!native_bc)require(gated==ordinary,"all consumers share one uncompressed upload without BC support");
            std::vector<std::uint32_t> expected;
            for(unsigned y=0;y<image->height;++y)for(unsigned x=0;x<image->width;++x)
                expected.push_back(at1::hd::decode_texel(*image,x,y));
            require(at1VkTextureGetFormat(gated->texture)==At1VkTextureFormat_RGBA8Unorm &&
                    pixels(f.gpu,gated->texture)==expected && gated->alpha==hw::pc_material::alpha_range(expected),
                    "expanded BC pixels and their material alpha bounds must be exact");
        }
        std::array<std::uint32_t,44> setup{};
        for(unsigned tfx=0;tfx<4;++tfx) for(auto gate : {64u,8u|1024u}) {
            setup[7]=(tfx<<20)|5u;
            for(const auto texture_flags : {0u,2u,8192u,2u|8192u}) {
                setup[0]=texture_flags|gate;
                const auto selected=f.sample_replacement(image,hw::replacement_requires_exact_alpha(setup.data()));
                require(selected==(texture_flags==(2u|8192u) ? gated : ordinary),
                        "use the integer BC3 image only when the comparison reads texture alpha");
            }
        }
    }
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
    std::array<std::uint32_t,256> colors{};
    colors[0]=0x80010203;colors[1]=0x80040506;
    const auto old_colors=colors;
    std::bitset<256> valid;valid.set(0);valid.set(1);
    auto alias=f.images.intern_palette(colors,valid);
    for(auto &view:views)view.palette=f.images.intern_palette(colors,valid);
    auto old_draw=f.sample(views[0]);
    expect(f.gpu,old_draw->texture,colors[0]);
    expect(f.gpu,f.sample(views[1])->texture,colors[1]);

    colors[0]=0x80112233;colors[1]=0x80445566;
    for(auto &view:views)view.palette=f.images.intern_palette(colors,valid);
    const auto before=allocation_calls;
    auto first=f.sample(views[0]);
    alias.reset();
    auto second=f.sample(views[1]);
    require(allocation_calls-before<=1,
            "retired palette sources must not retain one extra allocation for each changed image");
    expect(f.gpu,old_draw->texture,old_colors[0]);
    expect(f.gpu,first->texture,colors[0]);
    expect(f.gpu,second->texture,colors[1]);

    views[0].palette=f.images.intern_palette(old_colors,valid);
    const auto uploads=uploaded_bytes;
    expect(f.gpu,f.sample(views[0])->texture,old_colors[0]);
    require(uploaded_bytes==uploads,"republishing live palette colors must not upload again");
    old_draw.reset();
    const auto competing=f.sample(f.native(90,8,8,0x80998877u));
    const auto again=uploaded_bytes;
    expect(f.gpu,f.sample(views[0])->texture,old_colors[0]);
    require(uploaded_bytes==again,"another admission discarded a republished live palette");
    expect(f.gpu,competing->texture,0x80998877u);
}

static void decoder_reuse() {
    Fixture f;
    Registry owner;
    std::array<std::uint8_t,1> indices{0};
    std::array<std::uint8_t,4> colors{7,0,0,128};
    const auto indexed=owner.upload({1,0,0},{1,1,0x13},indices);
    const auto make=[&] {
        auto image=owner.upload({2,0,0},{1,1,0},colors);
        Texture view;
        view.width=view.height=1;
        view.images[0]=indexed;
        view.palette=owner.load_palette(*image,{{},0,1,0,0,PaletteOrder::linear});
        return f.sample(view);
    };
    const auto first=make();
    const auto uploads=uploaded_bytes, allocations=allocation_calls;
    for(unsigned i=0;i<32;++i) make();
    expect(f.gpu,make()->texture,0x80000007u);
    require(uploaded_bytes==uploads && allocation_calls==allocations,
            "unchanged indexed image must not submit repeated GPU uploads or allocations");
    colors[0]=9;
    auto changed=make();
    require(pixels(f.gpu,first->texture).front()==0x80000007u &&
          pixels(f.gpu,changed->texture).front()==0x80000009u,
          "changing the palette mutated a recorded image or decoded the wrong pixels");
    colors[0]=7;
    const auto restored_uploads=uploaded_bytes;
    expect(f.gpu,make()->texture,0x80000007u);
    require(uploaded_bytes==restored_uploads,"restoring live palette contents must not reupload");
    changed.reset();
    colors[0]=17;
    const auto before=allocation_calls;
    const auto later=make();
    require(allocation_calls==before,"changing only a retired CLUT must not allocate another image");
    expect(f.gpu,later->texture,0x80000011u);
    expect(f.gpu,first->texture,0x80000007u);
}

// A movie/texture revision can be replaced while its old draw remains alive.
// Exercise both directly uploadable rows and shapes that must be repacked.
static void direct_upload() {
    Fixture f;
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
        const auto old=f.sample(t);
        const auto mip=pixels(f.gpu,old->texture);
        require(std::equal(mip.begin(),mip.end(),texels.begin(),texels.begin()+6) &&
              old->alpha.minimum==1 && old->alpha.maximum==0xde,"direct prefix used padding or hidden rows");
        // Padded level 0 and unpadded level 1 in the same submission.
        t.levels=2;t.width=t.height=3;
        const std::array<std::uint32_t,4> lower{0x0f244887,0x11223344,0x104172bc,0xc0ad23f4};
        t.images[1]=owner.upload({8},{2,2,format},words(lower));
        const auto whole=f.sample(t);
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
        const auto crop=f.sample(t);
        require(pixels(f.gpu,crop->texture)==std::vector<std::uint32_t>{
              texels[0],texels[1],texels[3],texels[4],texels[6],texels[7]},"horizontal crop lost its source stride");
        const auto before=owner.snapshot();
        t.levels=1;t.width=3;t.height=2;
        payload[1]^=0xff;
        t.images[0]=owner.upload({7},{3,3,format},src);
        require(pixels(f.gpu,f.sample(t)->texture)[0]==(texels[0]^0xffu) && pixels(f.gpu,old->texture).front()==texels[0],
              "published draw changed when the source was replaced");
        owner.restore(before);
        t.images[0]=owner.find({7});
        require(pixels(f.gpu,f.sample(t)->texture)==mip,"restored source bytes differ from held draw");
    }
}

static void decoder_eviction() {
    Fixture f;
    constexpr unsigned size=1024;
    Registry owner;
    std::vector<std::uint8_t> indices(size*size,0);
    const auto indexed=owner.upload({1,0,0},{size,size,0x13},indices);
    const auto view=[&](unsigned color) {
        Texture t;
        t.images[0]=indexed;t.width=t.height=size;
        std::array<std::uint32_t,256> entries{};
        entries[0]=color;
        std::bitset<256> covered;covered.set(0);
        t.palette=owner.intern_palette(entries,covered);
        return f.sample(t);
    };
    const auto first=view(0);
    constexpr std::uint64_t budget=96ull<<20;
    const auto capacity=budget/first->bytes;
    for(unsigned n=1;n<capacity;++n)view(n);
    expect(f.gpu,view(0)->texture,0u);
    view(capacity);
    require(f.decoder.cache_usage().bytes<=budget,"cache exceeds its byte budget after eviction");
    expect(f.gpu,view(1)->texture,1u);
    expect(f.gpu,first->texture,0u);
}


}

int main(int argc,char **argv) {
    if(argc!=2)return 2;
    const std::string_view test=argv[1];
    if(test=="generated-mips" || test=="mips-without-af") {
        disable_af=test=="mips-without-af";
        generated_mips();
    } else if(test=="native-leases")native_leases();
    else if(test=="cancelled-native")cancelled_admission(0);
    else if(test=="cancelled-recycled")cancelled_admission(1);
    else if(test=="cancelled-mips")cancelled_admission(2);
    else if(test=="cancelled-hd")cancelled_admission(3);
    else if(test=="cancelled-rgb"){cancelled_admission(4);cancelled_admission(5);}
    else if(test=="admission-retry"){admission_retry(0);admission_retry(1);admission_retry(2);admission_retry(3);}
    else if(test=="deferred-sampling")deferred_sampling();
    else if(test=="texture-program")retained_texture_program();
    else if(test=="prepared-frames")retained_preparations();
    else if(test=="prepared-budget")preparation_budget();
    else if(test=="prepared-cancellation")preparation_cancellation();
    else if(test=="retired-storage"){retired_sampled_storage();same_layout_retirement();
        republished_source_keeps_warm_storage();lower_mip_retirement();}
    else if(test=="replacement-leases")replacement_leases();
    else if(test=="oversized-native")oversized(false);
    else if(test=="oversized-replacement")oversized(true);
    else if(test=="alpha-bounds")alpha_bounds();
    else if(test=="bc-admission" || test=="bc-unavailable"){disable_bc=test=="bc-unavailable";bc_admission();}
    else if(test=="shared-palette")shared_palette_retirement();
    else if(test=="decoder-reuse")decoder_reuse();
    else if(test=="direct-upload")direct_upload();
    else if(test=="decoder-eviction")decoder_eviction();
    else return 2;
    std::printf("PASS %s\n",argv[1]);
}
