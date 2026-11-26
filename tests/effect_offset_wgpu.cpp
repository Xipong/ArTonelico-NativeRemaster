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
    unsigned cases{},date_controls{},order_controls{},alpha_controls{},uv_controls{},filter_controls{},depth_controls{},consumer_controls{},fade_controls{};
    std::set<std::pair<bool,bool>> selected,selected_fade;

    Readback render(const model::Group &group,const Target &target,WGPUColor background={0,0,0,0}) {
        const auto encoder=wgpuDeviceCreateCommandEncoder(device,nullptr);assert(encoder);
        assert(clear.encode(encoder,{target.cv,target.dv,WGPULoadOp_Clear,background},nullptr,0,{}));
        const gpu::EffectTarget destination{target.cv,target.dv,nullptr,target.width,target.height,0xffffff};
        const auto work=renderer.prepare(group,destination,{0,255,255});
        if (!work) std::cerr<<"offset renderer refused "<<cases<<'\n';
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
    void check(const model::Group &source,const std::string &original) {
        assert(source.passes.size()==4 && source.surfaces.size()==2);
        // Expose the authored producer on the readback attachment. This keeps
        // its real HSE/image passes and all material policies, while omitting
        // the final projection already compared against the retail writer.
        auto producer=source;producer.surfaces={source.surfaces[1]};
        producer.passes={source.passes[1],source.passes[2]};
        for (auto &pass:producer.passes) std::visit([](auto &draw){draw.target=0;},pass);
        Target target(device,256,256);
        const auto result=render(producer,target);
        std::vector<Pixel> expected(256*256);
        std::ifstream file(original+".producer.rgba.bin",std::ios::binary);
        assert(file.read(reinterpret_cast<char*>(expected.data()),expected.size()*sizeof(Pixel)));
        unsigned mismatches=0;
        for (unsigned i=0;i<expected.size();++i) if (expected[i]!=result.color[i]) {
            if (mismatches<8) {
                const auto &a=expected[i],&b=result.color[i];
                std::cerr<<"offset pixel "<<i%256<<','<<i/256<<" expected "
                         <<unsigned(a[0])<<','<<unsigned(a[1])<<','<<unsigned(a[2])<<','<<unsigned(a[3])
                         <<" got "<<unsigned(b[0])<<','<<unsigned(b[1])<<','<<unsigned(b[2])<<','<<unsigned(b[3])<<'\n';
            }
            ++mismatches;
        }
        if (mismatches) {
            auto paint_only=producer;paint_only.passes.resize(1);
            const auto painted=render(paint_only,target);
            unsigned shown=0;
            for (unsigned i=0;i<expected.size() && shown<8;++i) if (expected[i]!=result.color[i]) {
                const auto &p=painted.color[i];
                std::cerr<<"offset predecessor "<<i%256<<','<<i/256<<" = "<<unsigned(p[0])<<','<<unsigned(p[1])<<','
                         <<unsigned(p[2])<<','<<unsigned(p[3])<<'\n';++shown;
            }
            std::cerr<<"offset pixel mismatch count="<<mismatches<<" source="<<original<<'\n';
        }
        assert(!mismatches);
        assert(std::ranges::all_of(result.depth,[](float z){return z==0;}));
        const auto &hse=std::get<model::HseDraw>(producer.passes[0]);
        const bool half=hse.transform.x_scale==.5f,linear=producer.images.front().linear;
        const bool faded=((hse.pose.parts.front().flags&1023)>>3)!=0;
        const bool controls=!faded && selected.emplace(half,linear).second;
        if (controls) {
            auto changed=producer;
            std::get<model::ImageQuad>(changed.passes[1]).material.destination_alpha=model::Material::DestinationAlpha::always;
            assert(render(changed,target)!=result);++date_controls;
            changed=producer;std::swap(changed.passes[0],changed.passes[1]);
            assert(render(changed,target)!=result);++order_controls;
            changed=producer;
            std::get<model::ImageQuad>(changed.passes[1]).material.blend=model::Material::Blend::source_over;
            assert(render(changed,target)!=result);++alpha_controls;
            changed=producer;
            std::get<model::ImageQuad>(changed.passes[1]).material.depth_write=true;
            assert(render(changed,target).depth!=result.depth);++depth_controls;
            if (linear) {
                changed=producer;for (auto &image:changed.images) image.linear=false;
                assert(render(changed,target)!=result);++filter_controls;
            }
        }
        if (faded && selected_fade.emplace(half,linear).second) {
            auto changed=producer;
            std::get<model::HseDraw>(changed.passes[0]).pose.parts.front().flags&=~(127u<<3);
            assert(render(changed,target)!=result);++fade_controls;
        }
        const auto &overlay=std::get<model::ImageQuad>(producer.passes[1]);
        if (!faded && overlay.vertices[0].u16!=8) {
            auto changed=producer;auto &quad=std::get<model::ImageQuad>(changed.passes[1]);
            for (unsigned i=0;i<4;++i) {
                quad.vertices[i].u16=8+(i&1)*4096;
                quad.vertices[i].v16=8+(i/2)*4096;
            }
            assert(render(changed,target)!=result);++uv_controls;
        }
        // Exercise the complete producer lifetime and its source-authored
        // screen/projected consumer over an independently initialized scene.
        Target scene(device,source.surfaces[0].clip.width,source.surfaces[0].clip.height);
        constexpr WGPUColor backdrop{32./255,48./255,64./255,1};
        const auto composited=render(source,scene,backdrop);
        expected.resize(640*448);
        std::ifstream scene_file(original+".scene.rgba.bin",std::ios::binary);
        assert(scene_file.read(reinterpret_cast<char*>(expected.data()),expected.size()*sizeof(Pixel)));
        mismatches=0;
        for (unsigned i=0;i<expected.size();++i) if (expected[i]!=composited.color[i]) {
            if (mismatches<8) {
                const auto &a=expected[i],&b=composited.color[i];
                std::cerr<<"offset scene pixel "<<i%640<<','<<i/640<<" expected "
                         <<unsigned(a[0])<<','<<unsigned(a[1])<<','<<unsigned(a[2])<<','<<unsigned(a[3])
                         <<" got "<<unsigned(b[0])<<','<<unsigned(b[1])<<','<<unsigned(b[2])<<','<<unsigned(b[3])<<'\n';
            }
            ++mismatches;
        }
        if (mismatches) std::cerr<<"offset scene mismatches="<<mismatches<<" source="<<original<<'\n';
        assert(!mismatches);
        assert(std::ranges::all_of(composited.depth,[](float z){return z==0;}));
        if (controls) {
            auto changed=source;
            std::get<model::SurfaceDraw>(changed.passes.back()).material.coverage=model::Material::Coverage::alpha;
            assert(render(changed,scene,backdrop)!=composited);++consumer_controls;
        }
        ++cases;
    }
    void finish() {
        assert(cases==240 && date_controls==4 && order_controls==4 && alpha_controls==4 &&
               depth_controls==4 && filter_controls==2 && uv_controls==144 && consumer_controls==4 && fade_controls==4 && !errors);
        std::cout<<"OFFSET_VULKAN cases="<<cases<<" independent_rgba_pixels="<<cases*(65536+640*448)
                 <<" rgba_mismatches=0 depth_mismatches=0 date_controls="<<date_controls
                 <<" order_controls="<<order_controls<<" alpha_controls="<<alpha_controls
                 <<" uv_controls="<<uv_controls<<" filter_controls="<<filter_controls
                 <<" depth_controls="<<depth_controls<<" consumer_controls="<<consumer_controls
                 <<" fade_controls="<<fade_controls<<" api_errors=0\n";
    }
};
std::unique_ptr<Witness> witness;
} // namespace

void offset_vulkan_check(const at1::effect_author::Group &group,const std::string &original) {
    if (!witness) witness=std::make_unique<Witness>();
    witness->check(group,original);
}
void offset_vulkan_finish() { assert(witness);witness->finish();witness.reset(); }
