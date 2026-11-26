// Standalone Vulkan replay: link upstream/runtime/engine/wgpu_scene.cpp and libwgpu_native.
#include "at1/wgpu_rgb24_compositor.hpp"
#include "at1/wgpu_scene.hpp"
#include <webgpu/wgpu.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <string_view>

namespace native = at1::wgpu_scene;
namespace {
using Color = std::array<std::uint8_t,4>;
constexpr unsigned w=9, h=7, width=29, height=23, pitch=256;
constexpr Color seed{23,67,131,191}, probe{0,255,0,255};
constexpr native::RGB24SceneProjection projection{width,height,width,4,7*width,8*height-12};
constexpr WGPUExtent3D extent{width,height,1};

WGPUTexture texture(WGPUDevice device,WGPUTextureFormat format,WGPUTextureUsage usage) {
    auto d=WGPU_TEXTURE_DESCRIPTOR_INIT;
    d.format=format; d.usage=usage; d.size=extent;
    auto result=wgpuDeviceCreateTexture(device,&d);
    assert(result);
    return result;
}
WGPUBuffer buffer(WGPUDevice device,std::uint64_t bytes,WGPUBufferUsage usage) {
    auto d=WGPU_BUFFER_DESCRIPTOR_INIT;
    d.size=bytes; d.usage=usage;
    auto result=wgpuDeviceCreateBuffer(device,&d);
    assert(result);
    return result;
}
void exercise(WGPUDevice device,WGPUQueue queue) {
    auto color=texture(device,native::Painter::color_format,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc);
    auto depth=texture(device,native::Painter::depth_format,WGPUTextureUsage_RenderAttachment);
    auto color_view=wgpuTextureCreateView(color,nullptr), depth_view=wgpuTextureCreateView(depth,nullptr);
    auto enc=wgpuDeviceCreateCommandEncoder(device,nullptr);
    assert(enc && color_view && depth_view);

    auto ca=WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    ca.view=color_view; ca.loadOp=WGPULoadOp_Clear; ca.storeOp=WGPUStoreOp_Store;
    ca.clearValue={seed[0]/255.0,seed[1]/255.0,seed[2]/255.0,seed[3]/255.0};
    auto da=WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    da.view=depth_view; da.depthLoadOp=WGPULoadOp_Clear; da.depthStoreOp=WGPUStoreOp_Store; da.depthClearValue=.4f;
    auto d=WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    d.colorAttachmentCount=1; d.colorAttachments=&ca; d.depthStencilAttachment=&da;
    const auto clear=wgpuCommandEncoderBeginRenderPass(enc,&d);
    assert(clear);
    wgpuRenderPassEncoderEnd(clear); wgpuRenderPassEncoderRelease(clear);

    native::RGB24Compositor compositor;
    assert(compositor.init(device) && compositor.init_scene_pipeline());
    std::array<std::array<std::uint8_t,w*h*3>,2> pixels{};
    for (unsigned n=0;n<w*h*3;++n) {
        pixels[0][n]=std::uint8_t((29*n+31)%256);
        pixels[1][n]=std::uint8_t((53*n+7)%256);
    }
    const auto source=compositor.prepare_source({pixels[0],pixels[1]},w,h);
    assert(source);
    constexpr unsigned alpha=57;
    constexpr std::array<unsigned,3> tint{110,89,155};
    const std::array<native::RGB24Coat,2> mats{{
        {0x80808080u,0x80000044u,0x30000u,0},
        {tint[0]|tint[1]<<8|tint[2]<<16|alpha<<24,0x80000044u,0x30000u,0}
    }};
    auto opt=mats;
    opt[0].mask=255u;
    assert(!compositor.prepare_scene(*source,opt,color_view,projection));
    opt=mats; opt[0].test|=0x4000u;
    assert(!compositor.prepare_scene(*source,opt,color_view,projection));
    auto job=compositor.prepare_scene(*source,mats,color_view,projection);
    auto stale=compositor.prepare_scene(*source,mats,color_view,projection);
    assert(job && stale && compositor.record_scene(enc,*job) && !compositor.record_scene(enc,*job));

    auto read=buffer(device,2*pitch*height,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    from.texture=color;
    auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
    to.buffer=read; to.layout.bytesPerRow=pitch; to.layout.rowsPerImage=height;
    wgpuCommandEncoderCopyTextureToBuffer(enc,&from,&to,&extent);

    // The same depth saved before the color publication rejects the far
    // sample and admits the near sample in a later real depth-tested draw.
    native::Painter painter;
    native::ImageMaterial material;
    assert(painter.init(device));
    assert(material.upload(painter.materials(),device,queue,1,1,std::as_bytes(std::span(probe)),false));
    constexpr auto rect=[](float z) {
        return std::array<native::Vertex,6>{{
            {-1,-1,z,0,0,1,1,1,1},{1,-1,z,0,0,1,1,1,1},{-1,1,z,0,0,1,1,1,1},
            {1,-1,z,0,0,1,1,1,1},{1,1,z,0,0,1,1,1,1},{-1,1,z,0,0,1,1,1,1}
        }};
    };
    constexpr auto far=rect(.8f), near=rect(.2f);
    auto vb=buffer(device,2*sizeof(far),WGPUBufferUsage_Vertex|WGPUBufferUsage_CopyDst);
    wgpuQueueWriteBuffer(queue,vb,0,far.data(),sizeof(far));
    wgpuQueueWriteBuffer(queue,vb,sizeof(far),near.data(),sizeof(near));
    const native::Draw far_draw{material.group(),0,6}, near_draw{material.group(),6,6};
    assert(painter.encode(enc,{color_view,depth_view,WGPULoadOp_Load},vb,12,std::span(&far_draw,1)));
    native::Pass load{color_view,depth_view,WGPULoadOp_Load};
    load.scissor={13,9,1,1};
    assert(painter.encode(enc,load,vb,12,std::span(&near_draw,1)));
    to.layout.offset=pitch*height;
    wgpuCommandEncoderCopyTextureToBuffer(enc,&from,&to,&extent);
    compositor.reset();
    assert(compositor.init(device) && compositor.init_scene_pipeline());
    assert(!compositor.prepare_scene(*source,mats,color_view,projection) && !compositor.record_scene(enc,*stale));

    auto commands=wgpuCommandEncoderFinish(enc,nullptr);
    assert(commands);
    wgpuQueueSubmit(queue,1,&commands);
    std::atomic_int ready{};
    auto map=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    map.mode=WGPUCallbackMode_AllowSpontaneous; map.userdata1=&ready;
    map.callback=[](WGPUMapAsyncStatus s,WGPUStringView,void *p,void *) {
        *static_cast<std::atomic_int*>(p)=s==WGPUMapAsyncStatus_Success ? 1 : -1;
    };
    wgpuBufferMapAsync(read,WGPUMapMode_Read,0,2*pitch*height,map);
    while (!ready) wgpuDevicePoll(device,true,nullptr);
    assert(ready==1);
    const auto *actual=static_cast<const Color *>(wgpuBufferGetConstMappedRange(read,0,2*pitch*height));
    assert(actual);
    unsigned phase_controls=0;
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        const double u=(x+.5-width/8.0)/(3*width/4.0), v=(y+.5-.5)/(height-2.0);
        Color expected=seed;
        if (0<=u && u<1 && 0<=v && v<1) {
            const auto sx=std::min(unsigned(std::floor(u*w+.5)),w-1);
            const auto sy=std::min(unsigned(std::floor(v*h+.5)),h-1);
            phase_controls+=(sx!=unsigned(u*w) || sy!=unsigned(v*h));
            for (unsigned i=0;i<3;++i) {
                const auto p=(sy*w+sx)*3+i;
                const int old=pixels[0][p], tint_current=std::min(255,int(pixels[1][p]*tint[i]/128));
                expected[i]=std::uint8_t(std::floor(((128-alpha)*old+alpha*tint_current)/128.0));
            }
        }
        const auto offset=y*pitch/4+x;
        assert(actual[offset]==expected);
        assert(actual[pitch*height/4+offset]==(x==13 && y==9 ? probe : expected));
    }
    assert(phase_controls>0);
    wgpuBufferUnmap(read);
    wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(enc);
    wgpuBufferRelease(vb); wgpuBufferRelease(read);
    wgpuTextureViewRelease(depth_view); wgpuTextureViewRelease(color_view);
    wgpuTextureRelease(depth); wgpuTextureRelease(color);
    std::printf("PASS %ux%u cut into %ux%u, exact RGBA and preserved depth, %u samples distinguish UV phase\n",w,h,width,height,phase_controls);
}
}

int main() {
    const auto instance=wgpuCreateInstance(nullptr);
    assert(instance);
    WGPUAdapter adapter{};
    auto opts=WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    opts.backendType=WGPUBackendType_Vulkan;
    auto acb=WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    acb.mode=WGPUCallbackMode_AllowProcessEvents; acb.userdata1=&adapter;
    acb.callback=[](WGPURequestAdapterStatus s,WGPUAdapter a,WGPUStringView,void *p,void*) {
        assert(s==WGPURequestAdapterStatus_Success); *static_cast<WGPUAdapter*>(p)=a;
    };
    wgpuInstanceRequestAdapter(instance,&opts,acb);
    while (!adapter) wgpuInstanceProcessEvents(instance);
    auto info=WGPU_ADAPTER_INFO_INIT;
    assert(wgpuAdapterGetInfo(adapter,&info)==WGPUStatus_Success && info.backendType==WGPUBackendType_Vulkan);
    std::printf("Vulkan: %.*s\n",int(info.device.length),info.device.data);
    wgpuAdapterInfoFreeMembers(info);
    WGPUDevice device{};
    auto dcb=WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode=WGPUCallbackMode_AllowProcessEvents; dcb.userdata1=&device;
    dcb.callback=[](WGPURequestDeviceStatus s,WGPUDevice d,WGPUStringView,void *p,void*) {
        assert(s==WGPURequestDeviceStatus_Success); *static_cast<WGPUDevice*>(p)=d;
    };
    wgpuAdapterRequestDevice(adapter,nullptr,dcb);
    while (!device) wgpuInstanceProcessEvents(instance);
    auto queue=wgpuDeviceGetQueue(device);
    assert(queue);
    exercise(device,queue);
    wgpuQueueRelease(queue); wgpuDeviceRelease(device); wgpuAdapterRelease(adapter); wgpuInstanceRelease(instance);
}
