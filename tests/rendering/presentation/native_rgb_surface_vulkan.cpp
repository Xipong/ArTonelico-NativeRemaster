#include "native_surface_resample.hpp"
#include "native_texture_cache.hpp"
#include <at1/vulkan.h>
#include <array>
#include <atomic>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <vector>

namespace hw=ps2::renderer::gpu::hw;
namespace {
constexpr unsigned width=8,height=4;
struct Context {
    At1VkInstance instance=at1VkCreateInstance(nullptr);

    At1VkDevice device{};
    std::atomic_uint errors{};
    Context() {
        assert(instance);

        auto descriptor=AT1_VK_DEVICE_DESCRIPTOR_INIT;
        descriptor.uncapturedErrorCallbackInfo.userdata1=&errors;
        descriptor.uncapturedErrorCallbackInfo.callback=[](At1VkDevice ,At1VkErrorType,At1VkStringView text,void *owner) {
            ++*static_cast<std::atomic_uint *>(owner);std::cerr.write(text.data,text.length)<<'\n';
        };
        device=at1VkCreateDevice(instance,&descriptor);assert(device);
    }
    ~Context() {
        at1VkDevicePoll(device,true,nullptr);assert(!errors);
        at1VkDeviceRelease(device);
        at1VkInstanceRelease(instance);
    }
};
struct Target {
    std::array<At1VkTexture,3> textures{};
    std::array<At1VkTexture,3> views{};
    explicit Target(At1VkDevice device,unsigned w=width,unsigned h=height) {
        constexpr std::array formats{At1VkTextureFormat_RGBA8Unorm,At1VkTextureFormat_R32Uint,At1VkTextureFormat_Depth32Float};
        auto descriptor=AT1_VK_TEXTURE_DESCRIPTOR_INIT;descriptor.size={w,h,1};
        for(unsigned i=0;i<3;++i) {
            descriptor.usage=(i==2 ? At1VkTextureUsage_DepthStencilAttachment : At1VkTextureUsage_ColorAttachment) |
                At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst|At1VkTextureUsage_TextureBinding;
            descriptor.format=formats[i];textures[i]=at1VkDeviceCreateTexture(device,&descriptor);assert(textures[i]);
            views[i]=at1VkTextureAddRef(textures[i]);assert(views[i]);
        }
    }
    ~Target() {
        for(auto view:views)at1VkTextureRelease(view);
        for(auto texture:textures)at1VkTextureRelease(texture);
    }
    hw::SurfaceResampler::Attachments attachments() const {return {views[0],views[1],views[2]};}
};
template<unsigned w,unsigned h>
using SurfacePixels=std::array<std::array<std::uint32_t,w*h>,3>;
using Pixels=SurfacePixels<width,height>;
template<unsigned w,unsigned h>
struct SurfaceReadback {
    static constexpr unsigned pitch=(w*4+255)&~255u,plane=pitch*h;
    At1VkBuffer buffer{};
    explicit SurfaceReadback(Context &context,const Target &target,At1VkEncoder encoder) {
        auto descriptor=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        descriptor.size=3*plane;descriptor.usage=At1VkBufferUsage_CopyDst;descriptor.memory=At1VkMemory_Readback;
        buffer=at1VkDeviceCreateBuffer(context.device,&descriptor);assert(buffer);
        auto from=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
        auto to=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
        to.buffer=buffer;to.layout.bytesPerRow=pitch;to.layout.rowsPerImage=h;
        constexpr At1VkExtent3D size{w,h,1};
        for(unsigned i=0;i<3;++i) {
            from.texture=target.textures[i];from.aspect=i==2?At1VkTextureAspect_DepthOnly:At1VkTextureAspect_All;
            to.layout.offset=i*plane;at1VkEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
        }
    }
    ~SurfaceReadback(){at1VkBufferRelease(buffer);}
    SurfacePixels<w,h> pixels(Context &context,At1VkSubmissionIndex producing) {
        at1VkDevicePoll(context.device,true,&producing);
        assert(!context.errors && at1VkBufferInvalidate(buffer,0,3*plane));
        const auto *bytes=static_cast<const std::byte *>(at1VkBufferHostPointer(buffer));assert(bytes);
        SurfacePixels<w,h> output;
        for(unsigned i=0;i<3;++i)for(unsigned y=0;y<h;++y)
            std::memcpy(output[i].data()+y*w,bytes+i*plane+y*pitch,w*4);
        return output;
    }
};
using Readback=SurfaceReadback<width,height>;

void check_rounded_projection(Context &context,hw::SurfaceResampler &surfaces,hw::TextureDecoder &decoder) {
    // Pixel-center rounding on these two axes cannot be represented by one
    // fixed-point slope per axis. Both indexed axes must survive a later chart.
    constexpr unsigned w=127,h=18,sw=254,sh=108;
    Target target(context.device,w,h);
    SurfacePixels<w,h> before;
    for(unsigned i=0;i<w*h;++i) {
        before[0][i]=(i*5743u)|((i%256u)<<24);
        before[1][i]=0x12ff0000u+i;
        before[2][i]=std::bit_cast<std::uint32_t>((i&1u) ? .25f : .5f);
    }
    std::vector<std::uint32_t> values(sw*sh);
    for(unsigned y=0;y<sh;++y)for(unsigned x=0;x<sw;++x)
        values[y*sw+x]=0xff000000u|(y<<12)|x;
    ::at1::hd::BlockPayload input(std::move(values));
    const auto enc=at1VkBeginEncoding(context.device);assert(enc);
    auto resident=decoder.acquire_rgb_surface(sw,sh,input,enc);
    const hw::SurfaceResampler::RgbSource source{sw,sh,resident->rgb_words,resident->texture,resident->rgb_binding};
    surfaces.restore(context.device,enc,target.attachments(),w,h,before[0],before[1],before[2]);
    surfaces.rgb24(context.device,enc,target.views[0],{w,h,.75f},source);
    SurfaceReadback<w,h> cropped(context,target,enc);
    // The even-width chart contains no destination center: clear the physical
    // attachment and preserve both depth planes without writing any RGB texels.
    Target empty(context.device);
    Pixels seed;
    seed[0].fill(0x11cda98au);seed[1].fill(0x98765432u);seed[2].fill(std::bit_cast<std::uint32_t>(.5f));
    surfaces.restore(context.device,enc,empty.attachments(),width,height,seed[0],seed[1],seed[2]);
    surfaces.rgb24(context.device,enc,empty.views[0],{width,height,0x1p-30f},source);
    Readback preserved(context,empty,enc);
    surfaces.rgb24(context.device,enc,empty.views[0],{width,height,0x1p-30f},source,false,
                   std::array<std::uint8_t,4>{0,0,0,0xb3});
    Readback cleared(context,empty,enc);
    auto command=at1VkEncoderFinish(enc);assert(command);
    auto receipt=at1VkSubmit(context.device,1,&command);assert(receipt);
    at1VkCommandBufferRelease(command);at1VkEncoderRelease(enc);
    auto expected=before;
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
        const float u=((float(x)+.5f)/float(w)-.125f)/.75f;
        if(u<0.f || u>=1.f)continue;
        const auto column=unsigned(std::floor(u*sw));
        const auto row=unsigned(((float(y)+.5f)/float(h))*sh);
        expected[0][y*w+x]=(before[0][y*w+x]&0xff000000u)|(row<<12)|column;
    }
    assert(cropped.pixels(context,receipt)==expected);
    assert(preserved.pixels(context,receipt)==seed);
    seed[0].fill(0xb3000000u);
    assert(cleared.pixels(context,receipt)==seed);
}

void check_reused_capture(Context &context,hw::SurfaceResampler &surfaces) {
    // A held menu backdrop may be drawn into either display bank. A new
    // backdrop and a changed chart must not alter earlier recorded samples.
    Target old_bank(context.device),new_bank(context.device);
    Pixels seed,a,b;
    for(unsigned i=0;i<width*height;++i) {
        seed[0][i]=0x123456u|((16u+5u*i)<<24u);
        seed[1][i]=0xf0000010u+i;
        seed[2][i]=std::bit_cast<std::uint32_t>((i&1u) ? .25f : .75f);
    }
    a=b=seed;
    for(unsigned i=0;i<width*height;++i) {
        a[0][i]=(i*31139u)&0xffffffu;
        b[0][i]=(0xf8316du-i*3971u)&0xffffffu;
    }
    const auto enc=at1VkBeginEncoding(context.device);assert(enc);
    for(const auto *bank:{&old_bank,&new_bank})
        surfaces.restore(context.device,enc,bank->attachments(),width,height,seed[0],seed[1],seed[2]);
    std::optional<Readback> original,repeated,changed_image,changed_chart;
    {
        Target first(context.device),second(context.device);
        hw::NativeRgbBinding binding_a,binding_b;
        surfaces.restore(context.device,enc,first.attachments(),width,height,a[0],a[1],a[2]);
        surfaces.restore(context.device,enc,second.attachments(),width,height,b[0],b[1],b[2]);
        surfaces.copy_rgb(context.device,enc,first.views[0],.75f,binding_a,old_bank.views[0],{width,height,.75f});
        original.emplace(context,old_bank,enc);
        surfaces.copy_rgb(context.device,enc,second.views[0],.75f,binding_b,new_bank.views[0],{width,height,.75f});
        changed_image.emplace(context,new_bank,enc);
        surfaces.copy_rgb(context.device,enc,first.views[0],.75f,binding_a,new_bank.views[0],{width,height,.75f});
        repeated.emplace(context,new_bank,enc);
        surfaces.copy_rgb(context.device,enc,first.views[0],.75f,binding_a,old_bank.views[0],{width,height,1.f});
        changed_chart.emplace(context,old_bank,enc);
    }
    // Both captures are already gone; only recorded work owns the former operands.
    auto command=at1VkEncoderFinish(enc);assert(command);
    auto receipt=at1VkSubmit(context.device,1,&command);assert(receipt);
    at1VkCommandBufferRelease(command);at1VkEncoderRelease(enc);
    auto projected=seed;
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        const auto i=y*width+x;
        const unsigned column=unsigned(((float(x)+.5f)/float(width)-.5f)*.75f*float(width)+.5f*float(width));
        projected[0][i]=(seed[0][i]&0xff000000u)|(a[0][y*width+column]&0xffffffu);
        a[0][i]|=seed[0][i]&0xff000000u;
        b[0][i]|=seed[0][i]&0xff000000u;
    }
    assert(original->pixels(context,receipt)==a);
    assert(repeated->pixels(context,receipt)==a);
    assert(changed_image->pixels(context,receipt)==b);
    assert(changed_chart->pixels(context,receipt)==projected);
}

}
int main() {
    Context context;
    Target centered(context.device),full(context.device),surround(context.device);
    Target scene(context.device),fading(context.device);
    hw::SurfaceResampler surfaces;
    surfaces.prepare(context.device);
    Pixels before;
    for(unsigned i=0;i<width*height;++i) {
        before[0][i]=0x123456u|((16u+5u*i)<<24u);
        before[1][i]=0xf0000010u+i;
        before[2][i]=std::bit_cast<std::uint32_t>(i%2?.25f:.75f);
    }
    const auto encoder=at1VkBeginEncoding(context.device);assert(encoder);
    for(const auto *target:{&centered,&full,&surround,&fading})
        surfaces.restore(context.device,encoder,target->attachments(),width,height,before[0],before[1],before[2]);
    Target solid(context.device);
    Pixels flat;
    flat[0].fill(0xe9194eb7u);
    flat[1].fill(0xfc000123u);
    flat[2].fill(std::bit_cast<std::uint32_t>(.375f));
    surfaces.restore(context.device,encoder,solid.attachments(),width,height,flat[0],flat[1],flat[2]);
    Readback flat_read(context,solid,encoder);
    surfaces.restore(context.device,encoder,solid.attachments(),width,height,before[0],flat[1],flat[2]);
    Readback mixed_read(context,solid,encoder);
    auto clamped=before;
    clamped[2][0]=std::bit_cast<std::uint32_t>(-2.f);
    clamped[2][1]=std::bit_cast<std::uint32_t>(2.f);
    surfaces.restore(context.device,encoder,solid.attachments(),width,height,clamped[0],clamped[1],clamped[2]);
    Readback clamped_read(context,solid,encoder);
    clamped[2][0]=0;
    clamped[2][1]=std::bit_cast<std::uint32_t>(1.f);
    auto fine=before[0];
    for(unsigned i=0;i<fine.size();++i)
        fine[i]=0xf0000080u|((73u*i)<<8)|(i%2u?0x00800000u:0x00190000u);
    surfaces.restore(context.device,encoder,scene.attachments(),width,height,fine,before[1],before[2]);
    hw::NativeRgbBinding held_raster;
    surfaces.copy_rgb(context.device,encoder,scene.views[0],.75f,held_raster,fading.views[0],{width,height,.75f});
    const std::array<std::uint32_t,8> original{
        0x010000ffu,0x0200ff00u,0x03ff0000u,0x04010203u,
        0x052a4b6cu,0x06020180u,0x07917253u,0x08ffffffu};
    hw::TextureDecoder decoder;
    assert(decoder.init(context.device));
    const auto image=[](unsigned w,unsigned h,auto &samples) {
        auto value=std::make_shared<::at1::hd::Image>();
        value->width=w;value->height=h;value->format=4;
        value->blocks=std::vector<std::uint32_t>(samples.begin(),samples.end());
        return value;
    };
    const auto immutable=image(4,2,original);
    const auto sample=[&](const auto &source) {
        return decoder.acquire_rgb_surface(source->width,source->height,source->blocks,encoder);
    };
    const auto view=[&](const auto &source) {
        const auto owned=sample(source);
        return hw::SurfaceResampler::RgbSource{source->width,source->height,owned->rgb_words,owned->texture,owned->rgb_binding};
    };
    const auto resident=sample(immutable);
    assert(resident->rgb_words && !resident->texture && !resident->alpha.known);
    surfaces.rgb24(context.device,encoder,full.views[0],{width,height,.5f},view(immutable));
    surfaces.rgb24(context.device,encoder,centered.views[0],{width,height,.5f},view(immutable));
    surfaces.rgb24(context.device,encoder,full.views[0],{width,height,1.f},view(immutable));
    Readback projected_read(context,full,encoder);
    Readback reused_read(context,centered,encoder);
    auto source=original;
    surfaces.rgb24(context.device,encoder,centered.views[0],{width,height,.5f},view(image(4,2,source)));
    // Recording a later source in the same submission cannot replace the
    // immutable pixels already used by the first target.
    source.fill(0x00b36629u);
    surfaces.rgb24(context.device,encoder,full.views[0],{width,height,1.f},view(image(4,2,source)));
    constexpr unsigned ambient_width=384;
    std::array<std::uint32_t,ambient_width> ambient;
    ambient.fill(0x00304050u);
    ambient.front()=0x00506070u;
    ambient.back()=0x0090a0b0u;
    surfaces.rgb24(context.device,encoder,surround.views[0],{width,height,.5f},view(image(ambient_width,1,ambient)),true);
    Readback centered_read(context,centered,encoder),full_read(context,full,encoder);
    Readback surround_read(context,surround,encoder);
    Readback fading_read(context,fading,encoder);
    const std::array<std::uint8_t,4> clear{0x25,0x47,0xa8,0x89};
    // Later material sampling uses the same texels and their exact alpha bounds.
    const auto material=decoder.acquire_replacement(immutable,false,encoder);
    assert(material->texture && !material->rgb_words);
    if(decoder.mip_filtering()) {
        // A 4x2 sampled image needs 4x2, 2x1 and 1x1 levels. The original
        // RGB buffer remains independently reusable by the surface passes.
        assert(material!=resident && resident->rgb_words && !resident->texture);
        assert(at1VkTextureGetMipLevelCount(material->texture)==3);
        assert(sample(immutable)==resident);
    } else {
        assert(material==resident && at1VkTextureGetMipLevelCount(material->texture)==1);
    }
    assert(material->alpha==hw::pc_material::alpha_range(original));
    assert(decoder.acquire_replacement(immutable,false,encoder)->texture==material->texture);
    surfaces.rgb24(context.device,encoder,centered.views[0],{width,height,.5f},view(immutable),false,clear);
    Readback cleared_read(context,centered,encoder);
    const auto command=at1VkEncoderFinish(encoder);assert(command);
    const auto producing=at1VkSubmit(context.device,1,&command);assert(producing);
    at1VkCommandBufferRelease(command);at1VkEncoderRelease(encoder);
    const auto a=centered_read.pixels(context,producing);
    const auto b=full_read.pixels(context,producing);
    const auto projected=projected_read.pixels(context,producing);
    const auto reused=reused_read.pixels(context,producing);
    assert(clamped_read.pixels(context,producing)==clamped);
    assert(flat_read.pixels(context,producing)==flat);
    flat[0]=before[0];
    assert(mixed_read.pixels(context,producing)==flat);
    const auto c=surround_read.pixels(context,producing);
    const auto d=fading_read.pixels(context,producing);
    const auto cleared=cleared_read.pixels(context,producing);
    // The projected center remains unchanged. The two outer strips continue
    // the adjacent authored edge toward a low-contrast common background.
    constexpr std::array<unsigned,width> ambient_rgb{
        0x001a100cu,0x0035383fu,0x00304050u,0x00304050u,
        0x00304050u,0x00304050u,0x0055585eu,0x001a100cu};
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        const auto i=y*width+x;
        const auto rgb=x<2 || x>=6 ? before[0][i]&0xffffffu : original[(y/2)*4+x-2]&0xffffffu;
        const auto clear_rgb=x<2 || x>=6 ? 0x00a84725u : original[(y/2)*4+x-2]&0xffffffu;
        assert(cleared[0][i]==(0x89000000u|clear_rgb));
        assert(cleared[1][i]==before[1][i] && cleared[2][i]==before[2][i]);
        assert(reused[0][i]==((before[0][i]&0xff000000u)|rgb));
        assert(a[0][i]==((before[0][i]&0xff000000u)|rgb));
        assert(projected[0][i]==((before[0][i]&0xff000000u)|(original[(y/2)*4+x/2]&0xffffffu)));
        assert(b[0][i]==((before[0][i]&0xff000000u)|0xb36629u));
        assert(c[0][i]==((before[0][i]&0xff000000u)|ambient_rgb[x]));
        assert(d[0][i]==((before[0][i]&0xff000000u)|(fine[i]&0xffffffu)));
        for(unsigned depth=1;depth<3;++depth) {
            assert(a[depth][i]==before[depth][i]);
            assert(b[depth][i]==before[depth][i]);
            assert(c[depth][i]==before[depth][i]);
            assert(d[depth][i]==before[depth][i]);
        }
    }
    check_rounded_projection(context,surfaces,decoder);
    check_reused_capture(context,surfaces);
    std::cout<<"Native RGB surface upload preserves alpha, both depth planes, projection and ordered source values\n";
}
