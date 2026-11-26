// Linked into the source-bound wave-family witness. The reference Group
// comes from the original retail dispatcher and author; the candidate Group
// comes from the packet-free native recipe. Neither is reconstructed from GS.
#include "at1/wgpu_effect.hpp"
#include <webgpu/wgpu.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstring>
#include <iostream>
#include <set>
#include <tuple>
#include <string_view>
#include <utility>

namespace {
namespace model = at1::effect_author;
namespace gpu = at1::wgpu_scene;
using Pixel = at1::hse_source::Pixel;
bool refuse_texture{}, refuse_vertex{};
unsigned texture_refusals{}, vertex_refusals{};
}

extern "C" {
WGPUTexture __real_wgpuDeviceCreateTexture(WGPUDevice, const WGPUTextureDescriptor *);
WGPUTexture __wrap_wgpuDeviceCreateTexture(WGPUDevice device, const WGPUTextureDescriptor *desc) {
    if (std::exchange(refuse_texture, false)) { ++texture_refusals; return nullptr; }
    return __real_wgpuDeviceCreateTexture(device, desc);
}
WGPUBuffer __real_wgpuDeviceCreateBuffer(WGPUDevice, const WGPUBufferDescriptor *);
WGPUBuffer __wrap_wgpuDeviceCreateBuffer(WGPUDevice device, const WGPUBufferDescriptor *desc) {
    if (refuse_vertex && (desc->usage & WGPUBufferUsage_Vertex)) { ++vertex_refusals; return nullptr; }
    return __real_wgpuDeviceCreateBuffer(device, desc);
}
}

namespace {
struct Attachment {
    WGPUTexture color{}, depth{};
    WGPUTextureView cv{}, dv{};
    unsigned width, height;
    Attachment(WGPUDevice device, unsigned w, unsigned h) : width(w), height(h) {
        auto desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
        desc.size = {w,h,1};
        desc.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
        desc.format = gpu::Painter::color_format;
        color = wgpuDeviceCreateTexture(device,&desc);
        desc.format = gpu::Painter::depth_format;
        depth = wgpuDeviceCreateTexture(device,&desc);
        assert(color && depth);
        cv = wgpuTextureCreateView(color,nullptr);
        dv = wgpuTextureCreateView(depth,nullptr);
        assert(cv && dv);
    }
    ~Attachment() {
        wgpuTextureViewRelease(cv); wgpuTextureViewRelease(dv);
        wgpuTextureRelease(color); wgpuTextureRelease(depth);
    }
};

struct Readback {
    std::vector<Pixel> color;
    std::vector<float> depth;
    bool operator==(const Readback &) const = default;
};

class Witness {
    WGPUInstance instance{};
    WGPUAdapter adapter{};
    WGPUDevice device{};
    WGPUQueue queue{};
    std::atomic_uint errors{};
    gpu::EffectRenderer renderer;
    gpu::Painter clear;
    unsigned cases{}, visible{}, wave_controls{}, order_controls{}, blend_controls{}, depth_controls{};
    std::set<std::tuple<std::uint32_t,std::uint32_t,std::size_t>> selected;
    std::set<std::size_t> shapes;
    std::set<std::pair<std::uint32_t,std::uint32_t>> modes;
    std::set<at1::effect_wave::Axis> axes, refusal_axes;

    Readback read(WGPUCommandEncoder encoder, const Attachment &target) {
        const auto pitch = (target.width*4+255)&~255u;
        const std::uint64_t plane = std::uint64_t(pitch)*target.height;
        auto desc = WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.size = plane*2;
        desc.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
        const auto buffer = wgpuDeviceCreateBuffer(device,&desc);
        assert(buffer);
        auto src = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        auto dst = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        src.texture = target.color;
        dst.buffer = buffer; dst.layout.bytesPerRow = pitch;
        const WGPUExtent3D extent{target.width,target.height,1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
        src.texture = target.depth; src.aspect = WGPUTextureAspect_DepthOnly;
        dst.layout.offset = plane;
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
        const auto commands = wgpuCommandEncoderFinish(encoder,nullptr);
        assert(commands);
        wgpuQueueSubmit(queue,1,&commands);
        auto cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        std::atomic_int mapped{};
        cb.mode = WGPUCallbackMode_AllowSpontaneous; cb.userdata1 = &mapped;
        cb.callback = [](WGPUMapAsyncStatus status,WGPUStringView,void *p,void *) {
            *static_cast<std::atomic_int *>(p) = status==WGPUMapAsyncStatus_Success ? 1 : -1;
        };
        wgpuBufferMapAsync(buffer,WGPUMapMode_Read,0,desc.size,cb);
        while (!mapped.load()) wgpuDevicePoll(device,true,nullptr);
        assert(mapped.load()==1);
        const auto *raw = static_cast<const std::byte *>(wgpuBufferGetConstMappedRange(buffer,0,desc.size));
        assert(raw);
        Readback result;
        result.color.resize(std::size_t(target.width)*target.height);
        result.depth.resize(result.color.size());
        for (unsigned y=0;y<target.height;++y) {
            std::memcpy(result.color.data()+std::size_t(y)*target.width,raw+std::size_t(y)*pitch,target.width*4);
            std::memcpy(result.depth.data()+std::size_t(y)*target.width,raw+plane+std::size_t(y)*pitch,target.width*4);
        }
        wgpuBufferUnmap(buffer); wgpuBufferRelease(buffer);
        wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(encoder);
        assert(errors.load()==0);
        return result;
    }

    // Surround the effect with ordinary scene work, including an opaque depth
    // blocker. This detects a lost load, unordered composite or depth reset.
    static model::Group marker(const model::ClipTransform &clip) {
        model::Group group;
        group.surfaces.push_back({clip});
        auto white = std::make_shared<model::RgbaImage>(model::RgbaImage{1,1,{{255,255,255,255}}});
        group.images.push_back({60000,model::Image::Rgba{white}});
        const auto vertex = [&](int x,int y) {
            return model::SpriteVertex{clip.x16+16*x,clip.y16+16*y,0xfffffe,8,8};
        };
        const auto middle = clip.width/3;
        group.passes.emplace_back(model::ImageQuad{0,60000,
            {vertex(middle-3,0),vertex(middle+3,0),vertex(middle-3,clip.height),vertex(middle+3,clip.height)},
            {{0,1,0,1},model::Material::Blend::source_over,{},true},{}});
        return group;
    }

    Readback render(const model::Group *group,const model::ClipTransform &clip,
                    const Attachment &target,float aperture, bool fail_texture=false, bool fail_vertex=false,
                    bool obstruct=true) {
        const gpu::EffectTarget destination{target.cv,target.dv,nullptr,target.width,target.height,0xffffffu,aperture};
        const auto encoder = wgpuDeviceCreateCommandEncoder(device,nullptr);
        assert(encoder && clear.encode(encoder,{target.cv,target.dv,WGPULoadOp_Clear,{17/255.,31/255.,47/255.,1}},nullptr,0,{}));
        if (obstruct) {
            const auto obstruction = renderer.prepare(marker(clip),destination,{});
            assert(obstruction && renderer.record(encoder,*obstruction));
        }
        if (group) {
            if (fail_texture || fail_vertex) {
                // A fresh owner makes the intended allocation unavoidable.
                gpu::EffectRenderer refusing;
                assert(refusing.init(device,queue,gpu::NearDepth::large));
                const auto old_textures = texture_refusals, old_vertices = vertex_refusals;
                refuse_texture = fail_texture; refuse_vertex = fail_vertex;
                const auto work = refusing.prepare(*group,destination,{0,255,255});
                assert(!work && !refuse_texture);
                assert(!fail_texture || texture_refusals==old_textures+1);
                assert(!fail_vertex || vertex_refusals>old_vertices);
                refuse_vertex = false;
            } else {
                const auto work = renderer.prepare(*group,destination,{0,255,255});
                assert(work && renderer.record(encoder,*work));
            }
        }
        return read(encoder,target);
    }

public:
    Witness() {
        instance = wgpuCreateInstance(nullptr); assert(instance);
        auto options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
        options.backendType = WGPUBackendType_Vulkan;
        auto acb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
        acb.mode = WGPUCallbackMode_AllowProcessEvents; acb.userdata1 = &adapter;
        acb.callback = [](WGPURequestAdapterStatus status,WGPUAdapter value,WGPUStringView,void *p,void *) {
            assert(status==WGPURequestAdapterStatus_Success);
            *static_cast<WGPUAdapter *>(p) = value;
        };
        wgpuInstanceRequestAdapter(instance,&options,acb);
        while (!adapter) wgpuInstanceProcessEvents(instance);
        auto info = WGPU_ADAPTER_INFO_INIT;
        assert(wgpuAdapterGetInfo(adapter,&info)==WGPUStatus_Success && info.backendType==WGPUBackendType_Vulkan);
        std::cout << "Wave-family Vulkan: " << std::string_view(info.description.data,info.description.length) << '\n';
        wgpuAdapterInfoFreeMembers(info);
        auto desc = WGPU_DEVICE_DESCRIPTOR_INIT;
        desc.uncapturedErrorCallbackInfo.userdata1 = &errors;
        desc.uncapturedErrorCallbackInfo.callback = [](const WGPUDevice *,WGPUErrorType,WGPUStringView message,void *p,void *) {
            ++*static_cast<std::atomic_uint *>(p);
            std::cerr.write(message.data,message.length) << '\n';
        };
        auto dcb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
        dcb.mode = WGPUCallbackMode_AllowProcessEvents; dcb.userdata1 = &device;
        dcb.callback = [](WGPURequestDeviceStatus status,WGPUDevice value,WGPUStringView,void *p,void *) {
            assert(status==WGPURequestDeviceStatus_Success);
            *static_cast<WGPUDevice *>(p) = value;
        };
        wgpuAdapterRequestDevice(adapter,&desc,dcb);
        while (!device) wgpuInstanceProcessEvents(instance);
        queue = wgpuDeviceGetQueue(device); assert(queue);
        assert(renderer.init(device,queue,gpu::NearDepth::large));
        assert(clear.init(device,gpu::NearDepth::large));
    }
    ~Witness() {
        wgpuDevicePoll(device,true,nullptr);
        if (!cases || !visible || !wave_controls || !order_controls || !blend_controls || !depth_controls || errors.load())
            std::cerr << "wave-family control cases=" << cases << " visible=" << visible << " waves=" << wave_controls
                      << " order=" << order_controls << " api_errors=" << errors.load() << '\n';
        assert(cases && visible==cases && wave_controls==cases && order_controls==cases &&
               blend_controls==cases && !errors.load());
        const std::set<std::pair<std::uint32_t,std::uint32_t>> expected_modes{
            {3,0},{4,0},{10,0},{10,1},{12,0},{17,0},{18,0},{19,0},{20,0},{21,0}};
        assert(modes==expected_modes && shapes.size()>=2 && axes.size()==2 && refusal_axes==axes);
        assert(depth_controls==2*axes.size());
        std::cout << "WAVE_FAMILY_VULKAN cases=" << cases << " visible=" << visible << " rgba_depth_mismatches=0 api_errors=0"
                  << " wave_controls=" << wave_controls << " order_controls=" << order_controls
                  << " blend_controls=" << blend_controls << " depth_controls=" << depth_controls << " mode_branches=" << modes.size()
                  << " strip_shapes=" << shapes.size() << " axes=" << axes.size()
                  << " texture_refusals=" << texture_refusals << " vertex_refusals=" << vertex_refusals << '\n';
        renderer.reset(); clear.reset();
        wgpuQueueRelease(queue); wgpuDeviceRelease(device);
        wgpuAdapterRelease(adapter); wgpuInstanceRelease(instance);
    }
    void compare(const model::Group &original,const model::Group &native,std::uint32_t mode,std::uint32_t subtype) {
        // Select the multi-generation source inputs once per dispatch identity
        // and strip extent. Both full and half-scale layouts must be exercised;
        // cycling mode numbers over one identical Group does not satisfy this.
        std::size_t strips{};
        unsigned composites{};
        auto axis=at1::effect_wave::Axis::horizontal_bands;
        for (const auto &pass:original.passes) if (const auto *draw=std::get_if<model::SurfaceDraw>(&pass)) {
            if (draw->target==0 && draw->wave) {
                ++composites;
                if (!strips) strips=draw->sprites.size();
                axis=draw->wave->axis;
            }
        }
        const auto branch_subtype=mode==10 ? subtype : 0;
        if (composites<3 || !strips || !selected.emplace(mode,branch_subtype,strips).second) return;
        shapes.insert(strips);
        modes.emplace(mode,branch_subtype);
        axes.insert(axis);
        const bool exercise_refusal=refusal_axes.insert(axis).second;
        assert(!original.surfaces.empty() && !native.surfaces.empty() &&
               original.surfaces.front().clip==native.surfaces.front().clip);
        const auto clip = original.surfaces.front().clip;
        for (const bool wide:{false,true}) {
            const Attachment target(device,wide ? 1280u : 640u,wide ? 720u : 448u);
            const float aperture = wide ? .75f : 1.f;
            const auto background = render(nullptr,clip,target,aperture);
            const auto expected = render(&original,clip,target,aperture);
            const auto actual = render(&native,clip,target,aperture);
            if (expected!=actual) {
                unsigned colors=0,depths=0;
                for (std::size_t i=0;i<expected.color.size();++i) {
                    colors += expected.color[i]!=actual.color[i];
                    depths += expected.depth[i]!=actual.depth[i];
                }
                std::cerr << "wave-family readback case=" << cases << " wide=" << wide << " rgba=" << colors << " depth=" << depths << '\n';
                std::abort();
            }
            visible += expected.color!=background.color;
            // A match must be sensitive to the wave itself and its ordering,
            // rather than merely comparing two blank or identical HSE paints.
            auto shifted = native;
            auto reordered = native;
            auto reblended = native;
            std::vector<model::Pass> composites;
            reordered.passes.clear();
            for (auto &pass:shifted.passes) if (auto *draw=std::get_if<model::SurfaceDraw>(&pass); draw && draw->wave) {
                for (auto &sprite:draw->sprites) for (auto &vertex:sprite.vertices) {
                    if (axis==at1::effect_wave::Axis::horizontal_bands) vertex.x16+=16*24;
                    else vertex.y16+=16*24;
                }
            }
            for (const auto &pass:native.passes) {
                const auto *draw=std::get_if<model::SurfaceDraw>(&pass);
                if (draw && !draw->target) composites.push_back(pass);
                else reordered.passes.push_back(pass);
            }
            std::reverse(composites.begin(),composites.end());
            reordered.passes.insert(reordered.passes.end(),composites.begin(),composites.end());
            wave_controls += render(&shifted,clip,target,aperture).color!=expected.color;
            order_controls += render(&reordered,clip,target,aperture).color!=expected.color;
            for (auto &pass:reblended.passes) if (auto *draw=std::get_if<model::SurfaceDraw>(&pass))
                if (draw->target==0 && draw->material.blend==model::Material::Blend::additive)
                    draw->material.blend=model::Material::Blend::source_over;
            blend_controls += render(&reblended,clip,target,aperture).color!=expected.color;
            // The surrounding depth writer must survive every admitted effect.
            for (std::size_t i=0;i<background.depth.size();++i) if (background.depth[i]>0) {
                assert(actual.depth[i]==background.depth[i]);
                assert(actual.color[i]==background.color[i]);
            }
            if (exercise_refusal) {
                assert(render(&native,clip,target,aperture,true,false)==background);
                assert(render(&native,clip,target,aperture,false,true)==background);
                const auto unobstructed=render(&native,clip,target,aperture,false,false,false);
                constexpr Pixel clear_color{17,31,47,255};
                unsigned occluded{};
                for (std::size_t i=0;i<background.depth.size();++i)
                    if (background.depth[i]>0 && unobstructed.color[i]!=clear_color) ++occluded;
                if (!occluded) {
                    unsigned left=target.width,right=0,top=target.height,bottom=0,drawn=0,blocked=0;
                    for (unsigned y=0;y<target.height;++y) for (unsigned x=0;x<target.width;++x) {
                        const auto i=std::size_t(y)*target.width+x;
                        blocked+=background.depth[i]>0;
                        if (unobstructed.color[i]!=clear_color) {
                            ++drawn; left=std::min(left,x); right=std::max(right,x);
                            top=std::min(top,y); bottom=std::max(bottom,y);
                        }
                    }
                    std::cerr<<"occlusion fixture mode="<<mode<<" wide="<<wide<<" drawn="<<drawn
                             <<" rect="<<left<<','<<top<<','<<right<<','<<bottom<<" blocked="<<blocked<<'\n';
                }
                assert(occluded>0);
                ++depth_controls;
            }
            ++cases;
        }
    }
};
}

void at1_wave_family_wgpu_compare(const at1::effect_author::Group &original,
                                  const at1::effect_author::Group &native,
                                  std::uint32_t mode,std::uint32_t subtype) {
    static Witness witness;
    witness.compare(original,native,mode,subtype);
}
