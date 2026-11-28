#include "../../../upstream/runtime/runtime/src/gs/gpu/authored_painter.cpp"
#include <array>
#include <atomic>
#include <cassert>
#include <webgpu/wgpu.h>

namespace hw=ps2::gs::gpu::hw;
namespace author=at1::effect_author;
using Pixel=at1::hse_source::Pixel;
constexpr Pixel red{255,0,0,255},green{0,255,0,255};

extern "C" WGPUTexture __real_wgpuDeviceCreateTexture(WGPUDevice,const WGPUTextureDescriptor *);
extern "C" WGPUTexture __wrap_wgpuDeviceCreateTexture(WGPUDevice device,const WGPUTextureDescriptor *original) {
    auto d=*original;
    // Test only: observe the private shadow without adding readback capability
    // to the shipping diagnostic or letting this target participate in scanout.
    if (d.format==WGPUTextureFormat_RGBA8Unorm && d.usage==WGPUTextureUsage_RenderAttachment)
        d.usage|=WGPUTextureUsage_CopySrc;
    return __real_wgpuDeviceCreateTexture(device,&d);
}

Pixel read(WGPUDevice device,WGPUQueue queue,WGPUTexture color) {
    auto bd=WGPU_BUFFER_DESCRIPTOR_INIT;
    bd.size=256; bd.usage=WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead;
    auto buf=wgpuDeviceCreateBuffer(device,&bd); assert(buf);
    auto enc=wgpuDeviceCreateCommandEncoder(device,nullptr); assert(enc);
    auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; from.texture=color; from.origin={4,4,0};
    auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; to.buffer=buf; to.layout.bytesPerRow=256; to.layout.rowsPerImage=1;
    const WGPUExtent3D size{1,1,1};
    wgpuCommandEncoderCopyTextureToBuffer(enc,&from,&to,&size);
    auto commands=wgpuCommandEncoderFinish(enc,nullptr); assert(commands);
    wgpuQueueSubmit(queue,1,&commands);
    std::atomic_int finished{0};
    auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode=WGPUCallbackMode_AllowProcessEvents; cb.userdata1=&finished;
    cb.callback=[](WGPUMapAsyncStatus s,WGPUStringView,void *p,void *) {
        *static_cast<std::atomic_int *>(p)=s==WGPUMapAsyncStatus_Success ? 1 : -1;
    };
    wgpuBufferMapAsync(buf,WGPUMapMode_Read,0,256,cb);
    while (!finished.load()) wgpuDevicePoll(device,true,nullptr);
    assert(finished==1);
    auto data=static_cast<const Pixel *>(wgpuBufferGetConstMappedRange(buf,0,256)); assert(data);
    const auto result=*data;
    wgpuBufferUnmap(buf); wgpuBufferRelease(buf);
    wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(enc);
    return result;
}

int main() {
    const auto instance=wgpuCreateInstance(nullptr);
    WGPUAdapter adapter{};
    auto options=WGPU_REQUEST_ADAPTER_OPTIONS_INIT; options.backendType=WGPUBackendType_Vulkan;
    auto request=WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    request.mode=WGPUCallbackMode_AllowProcessEvents; request.userdata1=&adapter;
    request.callback=[](WGPURequestAdapterStatus s,WGPUAdapter a,WGPUStringView,void *p,void *) {
        assert(s==WGPURequestAdapterStatus_Success); *static_cast<WGPUAdapter *>(p)=a;
    };
    wgpuInstanceRequestAdapter(instance,&options,request);
    while (!adapter) wgpuInstanceProcessEvents(instance);
    WGPUDevice device{};
    auto cb=WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    cb.mode=WGPUCallbackMode_AllowProcessEvents; cb.userdata1=&device;
    cb.callback=[](WGPURequestDeviceStatus s,WGPUDevice d,WGPUStringView,void *p,void *) {
        assert(s==WGPURequestDeviceStatus_Success); *static_cast<WGPUDevice *>(p)=d;
    };
    wgpuAdapterRequestDevice(adapter,nullptr,cb);
    while (!device) wgpuInstanceProcessEvents(instance);
    auto queue=wgpuDeviceGetQueue(device);
    assert(hw::authored_scene_init(device,queue));

    const auto image=[](Pixel pixel) {
        return std::make_shared<const author::RgbaImage>(author::RgbaImage{1,1,{pixel}});
    };
    const auto mesh=[](float z) {
        return std::make_shared<const author::MeshGeometry>(author::MeshGeometry{
            {{{-1,1,z,1},{}},{{1,1,z,1},{}},{{-1,-1,z,1},{}},{{1,-1,z,1},{}}},
            {0,1,2,1,3,2}});
    };
    author::Material opaque;
    opaque.depth_write=true;
    const author::Group group{{{{0,0,8,8}}},{{1,image(red),1,false},{2,image(green),2,false}},
        {author::MeshDraw{0,1,mesh(0.25f),0,6,opaque,{}},author::MeshDraw{0,2,mesh(0.75f),0,6,opaque,{}}}};
    assert(hw::draw_authored_shadow(group,1,2));
    assert(hw::draw_authored_shadow(group,1,2,hw::ShadowDepth::preview));
    assert(hw::gs_shadow.color!=hw::model_preview.color && hw::gs_shadow.depth!=hw::model_preview.depth);
    assert(read(device,queue,hw::gs_shadow.color)==green);
    assert(read(device,queue,hw::model_preview.color)==red);
    // New source clears both depth policies independently.
    auto far=group;
    far.passes.erase(far.passes.begin());
    assert(hw::draw_authored_shadow(far,2,2,hw::ShadowDepth::preview));
    assert(read(device,queue,hw::model_preview.color)==green);
    hw::authored_scene_device_reset();
    wgpuQueueRelease(queue); wgpuDeviceRelease(device); wgpuAdapterRelease(adapter); wgpuInstanceRelease(instance);
}
