#include "at1/native_model_tex2d.hpp"
#include "at1/wgpu_effect.hpp"
#include <webgpu/wgpu.h>

#include <array>
#include <atomic>
#include <cassert>
#include <iostream>
#include <iterator>
#include <string_view>
#include <vector>

namespace model = at1::native_model;
namespace gpu = at1::wgpu_scene;
namespace author = at1::effect_author;
namespace {
constexpr std::uint32_t width=173,height=149,pitch=768;
struct Texture {
    WGPUTexture image{};
    WGPUTextureView view{};
    Texture(WGPUDevice device,WGPUTextureFormat format,WGPUTextureUsage usage) {
        auto desc=WGPU_TEXTURE_DESCRIPTOR_INIT;
        desc.size={width,height,1}; desc.format=format; desc.usage=usage;
        image=wgpuDeviceCreateTexture(device,&desc); assert(image);
        view=wgpuTextureCreateView(image,nullptr); assert(view);
    }
    ~Texture() { wgpuTextureViewRelease(view); wgpuTextureRelease(image); }
};

void render(WGPUDevice device,WGPUQueue queue,const model::TexturedShapeDraw &owned) {
    const Texture color(device,gpu::Painter::color_format,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,WGPUTextureUsage_RenderAttachment);
    gpu::Painter clear; assert(clear.init(device));
    gpu::EffectRenderer renderer; assert(renderer.init(device,queue,gpu::NearDepth::small));
    const author::Group group{{{{0,0,width,height}}},{owned.image},{owned.draw}};
    const gpu::EffectTarget target{color.view,depth.view,{},width,height,1};
    const auto recording=renderer.prepare(group,target,{0,255,255});
    assert(recording);
    auto encoder=wgpuDeviceCreateCommandEncoder(device,nullptr); assert(encoder);
    const gpu::ScenePass initialize{{color.view,depth.view,WGPULoadOp_Clear,{0,0,0,0}}, {}};
    assert(clear.encode_ordered(encoder,nullptr,0,std::span(&initialize,1)));
    assert(renderer.record(encoder,*recording));
    auto desc=WGPU_BUFFER_DESCRIPTOR_INIT;
    desc.size=pitch*height; desc.usage=WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead;
    const auto rb=wgpuDeviceCreateBuffer(device,&desc); assert(rb);
    auto src=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; src.texture=color.image;
    auto dst=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; dst.buffer=rb;
    dst.layout.bytesPerRow=pitch; dst.layout.rowsPerImage=height;
    const WGPUExtent3D extent{width,height,1};
    wgpuCommandEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
    const auto commands=wgpuCommandEncoderFinish(encoder,nullptr); assert(commands);
    wgpuQueueSubmit(queue,1,&commands);
    std::atomic_int mapped{};
    auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT; cb.mode=WGPUCallbackMode_AllowSpontaneous; cb.userdata1=&mapped;
    cb.callback=[](WGPUMapAsyncStatus status,WGPUStringView,void *p,void*) {
        *static_cast<std::atomic_int*>(p)=status==WGPUMapAsyncStatus_Success?1:-1;
    };
    wgpuBufferMapAsync(rb,WGPUMapMode_Read,0,pitch*height,cb);
    while (!mapped) wgpuDevicePoll(device,true,nullptr);
    assert(mapped==1);
    const auto *bytes=static_cast<const char*>(wgpuBufferGetConstMappedRange(rb,0,pitch*height)); assert(bytes);
    for (std::uint32_t y=0;y<height;++y) std::cout.write(bytes+y*pitch,width*4);
    wgpuBufferUnmap(rb); wgpuBufferRelease(rb);
    wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(encoder);
}
} // namespace

#ifdef AT1_NATIVE_MODEL_LIVE
#include "native_model_author_wgpu.inc"
#endif

int main(int argc,char **argv) {
    const std::vector<std::uint8_t> source{std::istreambuf_iterator<char>(std::cin),{}};
#ifdef AT1_NATIVE_MODEL_LIVE
    const auto owned=publish_live(source,argc==2?argv[1]:"");
    if (!owned) return 2;
#else
    const auto model_source=model::decode_textured_shape(source);
    if (!model_source) return 2;
    (void)argc; (void)argv;
    // Deliberately nonconstant W. Camera is controlled here, not a claim that
    // the shipped camera would place the model in this target rectangle.
    const model::LocalToClip matrix{{{1.f/128,0,0,0},{0,1.f/128,0,0},{1.f/2048,0,0,0.5f},{1.f/1024,0,0,1}}};
    author::Material paint; paint.depth_write=true;
    const auto owned=model::build_textured_shape_draw(*model_source,matrix,0,7,1,paint,false);
    assert(owned && std::get<author::Image::Rgba>(owned->image.pixels)==model_source->pixels);
#endif
    assert(owned->draw.image==owned->image.ordinal && owned->draw.count==6);
    auto instance=wgpuCreateInstance(nullptr); assert(instance);
    WGPUAdapter adapter{};
    auto opts=WGPU_REQUEST_ADAPTER_OPTIONS_INIT; opts.backendType=WGPUBackendType_Vulkan;
    auto acb=WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    acb.mode=WGPUCallbackMode_AllowProcessEvents; acb.userdata1=&adapter;
    acb.callback=[](WGPURequestAdapterStatus s,WGPUAdapter a,WGPUStringView,void *p,void*) {
        assert(s==WGPURequestAdapterStatus_Success); *static_cast<WGPUAdapter*>(p)=a;
    };
    wgpuInstanceRequestAdapter(instance,&opts,acb);
    while (!adapter) wgpuInstanceProcessEvents(instance);
    auto info=WGPU_ADAPTER_INFO_INIT;
    assert(wgpuAdapterGetInfo(adapter,&info)==WGPUStatus_Success && info.backendType==opts.backendType);
    std::cerr<<"Vulkan adapter: "<<std::string_view(info.device.data,info.device.length)<<'\n';
    wgpuAdapterInfoFreeMembers(info);
    WGPUDevice device{};
    auto dcb=WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode=WGPUCallbackMode_AllowProcessEvents; dcb.userdata1=&device;
    dcb.callback=[](WGPURequestDeviceStatus s,WGPUDevice d,WGPUStringView,void *p,void*) {
        assert(s==WGPURequestDeviceStatus_Success); *static_cast<WGPUDevice*>(p)=d;
    };
    wgpuAdapterRequestDevice(adapter,nullptr,dcb);
    while (!device) wgpuInstanceProcessEvents(instance);
    const auto queue=wgpuDeviceGetQueue(device); assert(queue);
    render(device,queue,*owned);
    wgpuDevicePoll(device,true,nullptr);
    wgpuQueueRelease(queue); wgpuDeviceRelease(device); wgpuAdapterRelease(adapter); wgpuInstanceRelease(instance);
    return std::cout ? 0 : 3;
}
