#include "native_surface_resample.hpp"
#include <at1/hal.h>
#include <array>
#include <atomic>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <vector>

namespace hw=ps2::renderer::gpu::hw;
namespace {
constexpr unsigned width=8,height=4,pitch=256,plane=pitch*height;
struct Context {
    At1HalContext instance=at1HalCreateContext(nullptr);
    At1HalAdapter adapter{};
    At1HalDevice device{};
    At1HalQueue queue{};
    std::atomic_uint errors{};
    Context() {
        assert(instance);
        auto options=AT1_HAL_ADAPTER_OPTIONS_INIT;options.backendType=At1HalBackendType_Vulkan;
        adapter=at1HalSelectAdapter(instance,&options);assert(adapter);
        auto descriptor=AT1_HAL_DEVICE_DESCRIPTOR_INIT;
        descriptor.uncapturedErrorCallbackInfo.userdata1=&errors;
        descriptor.uncapturedErrorCallbackInfo.callback=[](const At1HalDevice*,At1HalErrorType,At1HalStringView text,void *owner) {
            ++*static_cast<std::atomic_uint *>(owner);std::cerr.write(text.data,text.length)<<'\n';
        };
        device=at1HalOpenDevice(adapter,&descriptor);assert(device);
        queue=at1HalDeviceGetQueue(device);assert(queue);
    }
    ~Context() {
        at1HalDevicePoll(device,true,nullptr);assert(!errors);
        at1HalQueueRelease(queue);at1HalDeviceRelease(device);
        at1HalAdapterRelease(adapter);at1HalContextRelease(instance);
    }
};
struct Target {
    std::array<At1HalTexture,3> textures{};
    std::array<At1HalTextureView,3> views{};
    explicit Target(At1HalDevice device) {
        constexpr std::array formats{At1HalTextureFormat_RGBA8Unorm,At1HalTextureFormat_R32Uint,At1HalTextureFormat_Depth32Float};
        auto descriptor=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;descriptor.size={width,height,1};
        descriptor.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc|At1HalTextureUsage_TextureBinding;
        for(unsigned i=0;i<3;++i) {
            descriptor.format=formats[i];textures[i]=at1HalDeviceCreateTexture(device,&descriptor);assert(textures[i]);
            views[i]=at1HalTextureCreateView(textures[i],nullptr);assert(views[i]);
        }
    }
    ~Target() {
        for(auto view:views)at1HalTextureViewRelease(view);
        for(auto texture:textures)at1HalTextureRelease(texture);
    }
    hw::SurfaceResampler::Attachments attachments() const {return {views[0],views[1],views[2]};}
};
using Pixels=std::array<std::array<std::uint32_t,width*height>,3>;
struct Readback {
    At1HalBuffer buffer{};
    explicit Readback(Context &context,const Target &target,At1HalEncoder encoder) {
        auto descriptor=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        descriptor.size=3*plane;descriptor.usage=At1HalBufferUsage_MapRead|At1HalBufferUsage_CopyDst;
        buffer=at1HalDeviceCreateBuffer(context.device,&descriptor);assert(buffer);
        auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
        to.buffer=buffer;to.layout.bytesPerRow=pitch;to.layout.rowsPerImage=height;
        constexpr At1HalExtent3D size{width,height,1};
        for(unsigned i=0;i<3;++i) {
            from.texture=target.textures[i];from.aspect=i==2?At1HalTextureAspect_DepthOnly:At1HalTextureAspect_All;
            to.layout.offset=i*plane;at1HalEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
        }
    }
    ~Readback(){at1HalBufferRelease(buffer);}
    Pixels pixels(Context &context) {
        std::atomic_int mapped{};
        auto callback=AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;callback.userdata1=&mapped;
        callback.callback=[](At1HalMapAsyncStatus result,At1HalStringView,void *owner) {
            *static_cast<std::atomic_int *>(owner)=result==At1HalMapAsyncStatus_Success?1:-1;
        };
        at1HalBufferMapAsync(buffer,At1HalMapMode_Read,0,3*plane,callback);
        while(!mapped)at1HalDevicePoll(context.device,true,nullptr);
        assert(mapped==1 && !context.errors);
        const auto *bytes=static_cast<const std::byte *>(at1HalBufferGetConstMappedRange(buffer,0,3*plane));assert(bytes);
        Pixels output;
        for(unsigned i=0;i<3;++i)for(unsigned y=0;y<height;++y)
            std::memcpy(output[i].data()+y*width,bytes+i*plane+y*pitch,width*4);
        at1HalBufferUnmap(buffer);return output;
    }
};
}
int main() {
    Context context;
    Target centered(context.device),full(context.device),surround(context.device);
    Target scene(context.device),fading(context.device);
    hw::SurfaceResampler surfaces;
    Pixels before;
    for(unsigned i=0;i<width*height;++i) {
        before[0][i]=0x123456u|((16u+5u*i)<<24u);
        before[1][i]=0xf0000010u+i;
        before[2][i]=std::bit_cast<std::uint32_t>(i%2?.25f:.75f);
    }
    const auto encoder=at1HalBeginEncoding(context.device,nullptr);assert(encoder);
    for(const auto *target:{&centered,&full,&surround,&fading})
        surfaces.restore(context.device,context.queue,encoder,target->attachments(),width,height,before[0],before[1],before[2]);
    auto fine=before[0];
    for(unsigned i=0;i<fine.size();++i)
        fine[i]=0xf0000080u|((73u*i)<<8)|(i%2u?0x00800000u:0x00190000u);
    surfaces.restore(context.device,context.queue,encoder,scene.attachments(),width,height,fine,before[1],before[2]);
    surfaces.copy_rgb(context.device,context.queue,encoder,scene.views[0],.75f,fading.views[0],{width,height,.75f});
    const std::array<std::uint32_t,8> original{
        0x010000ffu,0x0200ff00u,0x03ff0000u,0x04010203u,
        0x052a4b6cu,0x06020180u,0x07917253u,0x08ffffffu};
    auto source=original;
    surfaces.rgb24(context.device,encoder,centered.views[0],{width,height,.5f},4,2,source);
    // Recording a later source in the same submission cannot replace the
    // immutable pixels already used by the first target.
    source.fill(0x00b36629u);
    surfaces.rgb24(context.device,encoder,full.views[0],{width,height,1.f},4,2,source);
    constexpr unsigned ambient_width=384;
    std::array<std::uint32_t,ambient_width> ambient;
    ambient.fill(0x00304050u);
    ambient.front()=0x00506070u;
    ambient.back()=0x0090a0b0u;
    surfaces.rgb24(context.device,encoder,surround.views[0],{width,height,.5f},ambient_width,1,ambient,true);
    Readback centered_read(context,centered,encoder),full_read(context,full,encoder);
    Readback surround_read(context,surround,encoder);
    Readback fading_read(context,fading,encoder);
    const auto command=at1HalEncoderFinish(encoder,nullptr);assert(command);
    assert(at1HalSubmit(context.queue,1,&command));
    at1HalCommandBufferRelease(command);at1HalEncoderRelease(encoder);
    const auto a=centered_read.pixels(context);
    const auto b=full_read.pixels(context);
    const auto c=surround_read.pixels(context);
    const auto d=fading_read.pixels(context);
    // The projected center remains unchanged. The two outer strips continue
    // the adjacent authored edge toward a low-contrast common background.
    constexpr std::array<unsigned,width> ambient_rgb{
        0x001a100cu,0x0035383fu,0x00304050u,0x00304050u,
        0x00304050u,0x00304050u,0x0055585eu,0x001a100cu};
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        const auto i=y*width+x;
        const auto rgb=x<2 || x>=6 ? before[0][i]&0xffffffu : original[(y/2)*4+x-2]&0xffffffu;
        assert(a[0][i]==((before[0][i]&0xff000000u)|rgb));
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
    std::cout<<"Native RGB surface upload preserves alpha, both depth planes, projection and ordered source values\n";
}
