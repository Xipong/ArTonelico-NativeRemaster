#include "at1/wgpu_effect.hpp"
#include <webgpu/wgpu.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>
#include <set>

namespace {
namespace model=at1::effect_author;
namespace gpu=at1::wgpu_scene;
using Pixel=at1::hse_source::Pixel;
struct Readback {
    std::vector<Pixel> color;
    std::vector<float> depth;
    bool operator==(const Readback &) const=default;
};
struct Target {
    WGPUTexture color{},depth{};
    WGPUTextureView cv{},dv{};
    unsigned width,height;
    Target(WGPUDevice device,unsigned w,unsigned h):width(w),height(h) {
        auto desc=WGPU_TEXTURE_DESCRIPTOR_INIT;desc.size={w,h,1};
        desc.format=gpu::Painter::color_format;
        desc.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc|WGPUTextureUsage_TextureBinding;
        color=wgpuDeviceCreateTexture(device,&desc);
        desc.format=gpu::Painter::depth_format;
        desc.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc;
        depth=wgpuDeviceCreateTexture(device,&desc);assert(color && depth);
        cv=wgpuTextureCreateView(color,nullptr);dv=wgpuTextureCreateView(depth,nullptr);assert(cv && dv);
    }
    ~Target() {
        wgpuTextureViewRelease(cv);wgpuTextureViewRelease(dv);
        wgpuTextureRelease(color);wgpuTextureRelease(depth);
    }
};
class Witness {
    WGPUInstance instance{};
    WGPUAdapter adapter{};
    WGPUDevice device{};
    WGPUQueue queue{};
    std::atomic_uint errors{};
    gpu::Painter clear;
    gpu::EffectRenderer renderer;
    unsigned cases{},date_controls{},order_controls{},alpha_controls{},uv_controls{},filter_controls{},depth_controls{},coverage_controls{},blend_controls{};
    bool material_checked{},filter_checked{};
    unsigned seed_alpha{};

    Readback render(const model::Group &group,const Target &target) {
        const auto encoder=wgpuDeviceCreateCommandEncoder(device,nullptr);assert(encoder);
        const WGPUColor background{32./255,64./255,96./255,seed_alpha/255.};
        assert(clear.encode(encoder,{target.cv,target.dv,WGPULoadOp_Clear,background},nullptr,0,{}));
        const gpu::EffectTarget destination{target.cv,target.dv,nullptr,target.width,target.height,0xffffff};
        const auto work=renderer.prepare(group,destination,{0,255,255});
        if (!work) std::cerr<<"external renderer refused "<<cases<<'\n';
        assert(work && renderer.record(encoder,*work));
        const auto pitch=(target.width*4+255)&~255u;
        const std::uint64_t plane=std::uint64_t(pitch)*target.height;
        auto bd=WGPU_BUFFER_DESCRIPTOR_INIT;bd.size=2*plane;bd.usage=WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead;
        const auto buffer=wgpuDeviceCreateBuffer(device,&bd);assert(buffer);
        auto src=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;auto dst=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        src.texture=target.color;dst.buffer=buffer;dst.layout.bytesPerRow=pitch;
        const WGPUExtent3D extent{target.width,target.height,1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
        src.texture=target.depth;src.aspect=WGPUTextureAspect_DepthOnly;dst.layout.offset=plane;
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
        const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);assert(commands);
        wgpuQueueSubmit(queue,1,&commands);
        std::atomic_int mapped{};auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode=WGPUCallbackMode_AllowSpontaneous;cb.userdata1=&mapped;
        cb.callback=[](WGPUMapAsyncStatus status,WGPUStringView,void *p,void*) {
            *static_cast<std::atomic_int*>(p)=status==WGPUMapAsyncStatus_Success ? 1 : -1;
        };
        wgpuBufferMapAsync(buffer,WGPUMapMode_Read,0,bd.size,cb);
        while (!mapped.load()) wgpuDevicePoll(device,true,nullptr);
        assert(mapped.load()==1);
        const auto *bytes=static_cast<const std::byte*>(wgpuBufferGetConstMappedRange(buffer,0,bd.size));assert(bytes);
        Readback out;out.color.resize(std::size_t(target.width)*target.height);out.depth.resize(out.color.size());
        for (unsigned y=0;y<target.height;++y) {
            std::memcpy(out.color.data()+std::size_t(y)*target.width,bytes+std::size_t(y)*pitch,target.width*4);
            std::memcpy(out.depth.data()+std::size_t(y)*target.width,bytes+plane+std::size_t(y)*pitch,target.width*4);
        }
        wgpuBufferUnmap(buffer);wgpuBufferRelease(buffer);
        wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(encoder);assert(!errors);
        return out;
    }
public:
    Witness() {
        instance=wgpuCreateInstance(nullptr);assert(instance);
        auto options=WGPU_REQUEST_ADAPTER_OPTIONS_INIT;options.backendType=WGPUBackendType_Vulkan;
        auto acb=WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
        acb.mode=WGPUCallbackMode_AllowProcessEvents;acb.userdata1=&adapter;
        acb.callback=[](WGPURequestAdapterStatus status,WGPUAdapter a,WGPUStringView,void *p,void*) {
            assert(status==WGPURequestAdapterStatus_Success);*static_cast<WGPUAdapter*>(p)=a;
        };
        wgpuInstanceRequestAdapter(instance,&options,acb);
        while (!adapter) wgpuInstanceProcessEvents(instance);
        auto desc=WGPU_DEVICE_DESCRIPTOR_INIT;
        desc.uncapturedErrorCallbackInfo.userdata1=&errors;
        desc.uncapturedErrorCallbackInfo.callback=[](WGPUDevice const*,WGPUErrorType,WGPUStringView message,void *p,void*) {
            ++*static_cast<std::atomic_uint*>(p);
            std::cerr<<std::string_view(message.data,message.length)<<'\n';
        };
        auto dcb=WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
        dcb.mode=WGPUCallbackMode_AllowProcessEvents;dcb.userdata1=&device;
        dcb.callback=[](WGPURequestDeviceStatus status,WGPUDevice d,WGPUStringView,void *p,void*) {
            assert(status==WGPURequestDeviceStatus_Success);*static_cast<WGPUDevice*>(p)=d;
        };
        wgpuAdapterRequestDevice(adapter,&desc,dcb);
        while (!device) wgpuInstanceProcessEvents(instance);
        queue=wgpuDeviceGetQueue(device);assert(queue);
        assert(clear.init(device,gpu::NearDepth::large) && renderer.init(device,queue,gpu::NearDepth::large));
    }
    ~Witness() {
        renderer.reset();clear.reset();wgpuQueueRelease(queue);wgpuDeviceRelease(device);
        wgpuAdapterRelease(adapter);wgpuInstanceRelease(instance);
    }
    void check(const model::Group &source,const std::string &original,unsigned alpha,bool overlap) {
        assert(source.surfaces.size()==3 && source.passes.size()==5);
        seed_alpha=alpha;
        Target target(device,640,448);
        const auto result=render(source,target);
        std::vector<Pixel> expected(640*448);
        std::ifstream file(original+".rgba.bin",std::ios::binary);
        assert(file.read(reinterpret_cast<char*>(expected.data()),expected.size()*sizeof(Pixel)));
        unsigned mismatches=0;
        for (unsigned i=0;i<expected.size();++i) if (expected[i]!=result.color[i]) {
            if (mismatches<8) {
                const auto &a=expected[i],&b=result.color[i];
                std::cerr<<"external pixel "<<i%640<<','<<i/640<<" expected "
                         <<unsigned(a[0])<<','<<unsigned(a[1])<<','<<unsigned(a[2])<<','<<unsigned(a[3])
                         <<" got "<<unsigned(b[0])<<','<<unsigned(b[1])<<','<<unsigned(b[2])<<','<<unsigned(b[3])<<'\n';
            }
            ++mismatches;
        }
        if (mismatches) {
            std::cerr<<"external pixel mismatch count="<<mismatches<<" source="<<original<<'\n';
            std::ofstream dump(original+".native.rgba.bin",std::ios::binary);
            assert(dump.write(reinterpret_cast<const char*>(result.color.data()),result.color.size()*sizeof(Pixel)));
        }
        assert(!mismatches && std::ranges::all_of(result.depth,[](float z){return z==0;}));
        const auto &fan=std::get<model::SurfaceMesh>(source.passes[3]);
        assert(fan.count==600 && fan.source==2 && fan.target==0);
        const bool packed=source.surfaces[0].encoding==model::Surface::Encoding::rgb5a1;
        if (packed && fan.material.destination_alpha!=model::Material::DestinationAlpha::always && date_controls<2) {
            auto changed=source;
            std::get<model::SurfaceMesh>(changed.passes[3]).material.destination_alpha=
                fan.material.destination_alpha==model::Material::DestinationAlpha::one ?
                    model::Material::DestinationAlpha::zero : model::Material::DestinationAlpha::one;
            assert(render(changed,target)!=result);++date_controls;
        }
        if (packed && fan.material.destination_alpha==model::Material::DestinationAlpha::always && !material_checked) {
            auto changed=source;
            auto &clamped=std::get<model::SurfaceMesh>(changed.passes[3]);
            clamped.address=model::Image::Address::clamp;
            // The generic clamped-mesh contract admits unit UV only. This
            // source fan lies wholly above one on both axes, so a clamped
            // sampler is equivalently represented by a constant edge UV.
            auto clamped_mesh=std::make_shared<model::MeshGeometry>(*fan.geometry);
            for (auto &vertex:clamped_mesh->vertices) for (auto &uv:vertex.uv) {assert(uv>=1);uv=1;}
            clamped.geometry=std::move(clamped_mesh);
            assert(render(changed,target)!=result);++uv_controls;
            changed=source;
            std::get<model::SurfaceMesh>(changed.passes[3]).material.blend=model::Material::Blend::source_over_replace_alpha;
            assert(render(changed,target)!=result);++blend_controls;
            changed=source;
            std::get<model::SurfaceMesh>(changed.passes[3]).material.blend=model::Material::Blend::additive;
            assert(render(changed,target)!=result);++alpha_controls;
            changed=source;
            std::get<model::SurfaceMesh>(changed.passes[3]).material.depth_write=true;
            assert(render(changed,target).depth!=result.depth);++depth_controls;
            material_checked=true;
        }
        if (packed && fan.linear && fan.material.destination_alpha==model::Material::DestinationAlpha::always && !filter_checked) {
            auto changed=source;
            std::get<model::SurfaceMesh>(changed.passes[3]).linear=false;
            assert(render(changed,target)!=result);++filter_controls;
            changed=source;
            std::get<model::SurfaceMesh>(changed.passes[3]).material.coverage=model::Material::Coverage::alpha;
            assert(render(changed,target)!=result);++coverage_controls;
            filter_checked=true;
        }
        if (overlap) {
            auto changed=source;
            auto mesh=std::make_shared<model::MeshGeometry>(*fan.geometry);
            for (unsigned i=0;i<fan.count;i+=3)
                std::copy_n(fan.geometry->indices.begin()+fan.count-i-3,3,mesh->indices.begin()+i);
            std::get<model::SurfaceMesh>(changed.passes[3]).geometry=std::move(mesh);
            assert(render(changed,target)!=result);++order_controls;
        }
        ++cases;
    }
    void finish() {
        assert(cases==26 && date_controls==2 && order_controls==2 && alpha_controls==1 &&
               uv_controls==1 && filter_controls==1 && depth_controls==1 && coverage_controls==1 && blend_controls==1 && !errors);
        std::cout<<"EXTERNAL_VULKAN cases="<<cases<<" independent_rgba_pixels="<<cases*640*448
                 <<" rgba_mismatches=0 depth_mismatches=0 date_controls="<<date_controls
                 <<" order_controls="<<order_controls<<" alpha_controls="<<alpha_controls
                 <<" uv_controls="<<uv_controls<<" filter_controls="<<filter_controls
                 <<" depth_controls="<<depth_controls<<" coverage_controls="<<coverage_controls
                 <<" blend_controls="<<blend_controls<<" api_errors=0\n";
    }
};
std::unique_ptr<Witness> witness;
} // namespace

void external_vulkan_check(const at1::effect_author::Group &group,const std::string &original,unsigned alpha,bool overlap) {
    if (!witness) witness=std::make_unique<Witness>();
    witness->check(group,original,alpha,overlap);
}
void external_vulkan_finish() { assert(witness);witness->finish();witness.reset(); }
