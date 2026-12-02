// Linked into the retail recipe witness. Both inputs originate in that test:
// the first from the original AOT author, the second from the native recipe.
#include "at1/wgpu_effect.hpp"
#include <at1/hal.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstring>
#include <iostream>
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
At1HalTexture __real_at1HalDeviceCreateTexture(At1HalDevice, const At1HalTextureDescriptor *);
At1HalTexture __wrap_at1HalDeviceCreateTexture(At1HalDevice device, const At1HalTextureDescriptor *desc) {
    if (std::exchange(refuse_texture, false)) { ++texture_refusals; return nullptr; }
    return __real_at1HalDeviceCreateTexture(device, desc);
}
At1HalBuffer __real_at1HalDeviceCreateBuffer(At1HalDevice, const At1HalBufferDescriptor *);
At1HalBuffer __wrap_at1HalDeviceCreateBuffer(At1HalDevice device, const At1HalBufferDescriptor *desc) {
    if (refuse_vertex && (desc->usage & At1HalBufferUsage_Vertex)) { ++vertex_refusals; return nullptr; }
    return __real_at1HalDeviceCreateBuffer(device, desc);
}
}

namespace {
struct Attachment {
    At1HalTexture color{}, depth{};
    At1HalTextureView cv{}, dv{};
    unsigned width, height;
    Attachment(At1HalDevice device, unsigned w, unsigned h) : width(w), height(h) {
        auto desc = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
        desc.size = {w,h,1};
        desc.usage = At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc;
        desc.format = gpu::Painter::color_format;
        color = at1HalDeviceCreateTexture(device,&desc);
        desc.format = gpu::Painter::depth_format;
        depth = at1HalDeviceCreateTexture(device,&desc);
        assert(color && depth);
        cv = at1HalTextureCreateView(color,nullptr);
        dv = at1HalTextureCreateView(depth,nullptr);
        assert(cv && dv);
    }
    ~Attachment() {
        at1HalTextureViewRelease(cv); at1HalTextureViewRelease(dv);
        at1HalTextureRelease(color); at1HalTextureRelease(depth);
    }
};

struct Readback {
    std::vector<Pixel> color;
    std::vector<float> depth;
    bool operator==(const Readback &) const = default;
};

class Witness {
    At1HalContext instance{};
    At1HalAdapter adapter{};
    At1HalDevice device{};
    At1HalQueue queue{};
    std::atomic_uint errors{};
    gpu::EffectRenderer renderer;
    gpu::Painter clear;
    unsigned cases{}, visible{}, wave_controls{}, order_controls{}, world_cases{};

    Readback read(At1HalEncoder encoder, const Attachment &target) {
        const auto pitch = (target.width*4+255)&~255u;
        const std::uint64_t plane = std::uint64_t(pitch)*target.height;
        auto desc = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        desc.size = plane*2;
        desc.usage = At1HalBufferUsage_CopyDst | At1HalBufferUsage_MapRead;
        const auto buffer = at1HalDeviceCreateBuffer(device,&desc);
        assert(buffer);
        auto src = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        auto dst = AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
        src.texture = target.color;
        dst.buffer = buffer; dst.layout.bytesPerRow = pitch;
        const At1HalExtent3D extent{target.width,target.height,1};
        at1HalEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
        src.texture = target.depth; src.aspect = At1HalTextureAspect_DepthOnly;
        dst.layout.offset = plane;
        at1HalEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
        const auto commands = at1HalEncoderFinish(encoder,nullptr);
        assert(commands);
        at1HalSubmit(queue,1,&commands);
        auto cb = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
        std::atomic_int mapped{};
        cb.userdata1 = &mapped;
        cb.callback = [](At1HalMapAsyncStatus status,At1HalStringView,void *p) {
            *static_cast<std::atomic_int *>(p) = status==At1HalMapAsyncStatus_Success ? 1 : -1;
        };
        at1HalBufferMapAsync(buffer,At1HalMapMode_Read,0,desc.size,cb);
        while (!mapped.load()) at1HalDevicePoll(device,true,nullptr);
        assert(mapped.load()==1);
        const auto *raw = static_cast<const std::byte *>(at1HalBufferGetConstMappedRange(buffer,0,desc.size));
        assert(raw);
        Readback result;
        result.color.resize(std::size_t(target.width)*target.height);
        result.depth.resize(result.color.size());
        for (unsigned y=0;y<target.height;++y) {
            std::memcpy(result.color.data()+std::size_t(y)*target.width,raw+std::size_t(y)*pitch,target.width*4);
            std::memcpy(result.depth.data()+std::size_t(y)*target.width,raw+plane+std::size_t(y)*pitch,target.width*4);
        }
        at1HalBufferUnmap(buffer); at1HalBufferRelease(buffer);
        at1HalCommandBufferRelease(commands); at1HalEncoderRelease(encoder);
        assert(errors.load()==0);
        return result;
    }

    // Surround the effect with ordinary scene work, including an opaque depth
    // blocker. This detects a lost load, unordered composite or depth reset.
    static model::Group marker(const model::ClipTransform &clip,int center,int depth) {
        model::Group group;
        group.surfaces.push_back({clip});
        auto white = std::make_shared<model::RgbaImage>(model::RgbaImage{1,1,{{255,255,255,255}}});
        group.images.push_back({60000,model::Image::Rgba{white}});
        const auto vertex = [&](int x,int y) {
            return model::SpriteVertex{clip.x16+16*x,clip.y16+16*y,depth,8,8};
        };
        group.passes.emplace_back(model::ImageQuad{0,60000,
            {vertex(center-3,0),vertex(center+3,0),vertex(center-3,clip.height),vertex(center+3,clip.height)},
            {{0,1,0,1},model::Material::Blend::source_over,{},true},{}});
        return group;
    }

    Readback render(const model::Group *group,const model::ClipTransform &clip,
                    const Attachment &target,float aperture, bool fail_texture=false, bool fail_vertex=false,
                    int blocker_x=-1, int blocker_z=0xfffffe, unsigned depth_max=0xffffffu) {
        const gpu::EffectTarget destination{target.cv,target.dv,nullptr,target.width,target.height,depth_max,aperture};
        const auto encoder = at1HalBeginEncoding(device,nullptr);
        assert(encoder && clear.encode(encoder,{target.cv,target.dv,At1HalLoadOp_Clear,{17/255.,31/255.,47/255.,1}},nullptr,0,{}));
        const auto obstruction = renderer.prepare(marker(clip,blocker_x<0 ? clip.width/2 : blocker_x,blocker_z),destination,{});
        assert(obstruction && renderer.record(encoder,*obstruction));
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
        instance = at1HalCreateContext(nullptr); assert(instance);
        auto options = AT1_HAL_ADAPTER_OPTIONS_INIT;
        options.backendType = At1HalBackendType_Vulkan;
        adapter = at1HalSelectAdapter(instance,&options);
        assert(adapter);
        auto info = AT1_HAL_ADAPTER_INFO_INIT;
        assert(at1HalAdapterGetInfo(adapter,&info)==At1HalStatus_Success && info.backendType==At1HalBackendType_Vulkan);
        std::cout << "Effect Vulkan: " << std::string_view(info.description.data,info.description.length) << '\n';
        at1HalAdapterInfoFreeMembers(info);
        auto desc = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
        desc.uncapturedErrorCallbackInfo.userdata1 = &errors;
        desc.uncapturedErrorCallbackInfo.callback = [](const At1HalDevice *,At1HalErrorType,At1HalStringView message,void *p) {
            ++*static_cast<std::atomic_uint *>(p);
            std::cerr.write(message.data,message.length) << '\n';
        };
        device = at1HalOpenDevice(adapter,&desc);
        assert(device);
        queue = at1HalDeviceGetQueue(device); assert(queue);
        assert(renderer.init(device,queue,gpu::NearDepth::large));
        assert(clear.init(device,gpu::NearDepth::large));
    }
    ~Witness() {
        at1HalDevicePoll(device,true,nullptr);
        if (!world_cases) {
            if (!cases || !visible || !wave_controls || !order_controls || errors.load())
                std::cerr << "mode5 control cases=" << cases << " visible=" << visible << " waves=" << wave_controls
                          << " order=" << order_controls << " api_errors=" << errors.load() << '\n';
            assert(cases && visible && wave_controls && order_controls && !errors.load());
            std::cout << "MODE5_VULKAN cases=" << cases << " visible=" << visible << " rgba_depth_mismatches=0 api_errors=0"
                      << " wave_controls=" << wave_controls << " order=" << order_controls << '\n';
        }
        renderer.reset(); clear.reset();
        at1HalQueueRelease(queue); at1HalDeviceRelease(device);
        at1HalAdapterRelease(adapter); at1HalContextRelease(instance);
    }
    bool compare_projected_world(const model::Group &original,const model::Group &native,bool depth_tie) {
        const auto clip=original.surfaces.front().clip;
        const Attachment target(device,clip.width,clip.height);
        constexpr int clear_depth=0;
        constexpr unsigned depth_max=65535;
        const int blocker_x=depth_tie ? 450 : 600;
        const int blocker_z=depth_tie ? 38712 : clear_depth;
        const auto background=render(nullptr,clip,target,1,false,false,blocker_x,blocker_z,depth_max);
        const auto expected=render(&original,clip,target,1,false,false,blocker_x,blocker_z,depth_max);
        const auto actual=render(&native,clip,target,1,false,false,blocker_x,blocker_z,depth_max);
        // Keep both probes sensitive to the projected value. At the aperture
        // the first column enters on row 208; at the blocker the exact depth
        // passes GreaterEqual while a one-unit nearer blocker wins.
        if (depth_tie) {
            const auto one_nearer=render(&original,clip,target,1,false,false,blocker_x,blocker_z+1,depth_max);
            const auto sample=150*target.width+blocker_x;
            assert(expected.color[sample]!=background.color[sample]);
            assert(one_nearer.color[sample]==background.color[sample]);
            assert(expected.depth[sample]==float(blocker_z)/65536.f);
        } else {
            assert(expected.color[207*target.width]==background.color[207*target.width]);
            assert(expected.color[208*target.width]!=background.color[208*target.width]);
        }
        unsigned rgba=0,depth=0;
        for (std::size_t i=0;i<expected.color.size();++i) {
            rgba+=expected.color[i]!=actual.color[i];
            depth+=expected.depth[i]!=actual.depth[i];
        }
        ++world_cases;
        std::cerr << "PROJECTED_HSE_VULKAN case=" << (depth_tie ? "depth" : "aperture")
                  << " rgba_mismatches=" << rgba << " depth_mismatches=" << depth << std::endl;
        return rgba==0 && depth==0;
    }
    void compare(const model::Group &original,const model::Group &native) {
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
                std::cerr << "mode5 readback case=" << cases << " wide=" << wide << " rgba=" << colors << " depth=" << depths << '\n';
                std::abort();
            }
            visible += expected.color!=background.color;
            // A match must be sensitive to the wave itself and its ordering,
            // rather than merely comparing two blank or identical HSE paints.
            auto shifted = native;
            auto reordered = native;
            std::vector<model::Pass> composites;
            reordered.passes.clear();
            for (auto &pass:shifted.passes) if (auto *draw=std::get_if<model::SurfaceDraw>(&pass); draw && draw->wave) {
                if(draw->resident)draw->resident->box[1]+=24;
                for (auto &sprite:draw->sprites) for (auto &vertex:sprite.vertices) vertex.y16+=16*24;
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
            // The surrounding depth writer must survive every admitted effect.
            for (std::size_t i=0;i<background.depth.size();++i) if (background.depth[i]>0) {
                assert(actual.depth[i]==background.depth[i]);
                assert(actual.color[i]==background.color[i]);
            }
            if (cases<2) {
                assert(render(&native,clip,target,aperture,true,false)==background);
                assert(render(&native,clip,target,aperture,false,true)==background);
            }
            ++cases;
        }
    }
};
}

void at1_mode5_wgpu_compare(const at1::effect_author::Group &original,const at1::effect_author::Group &native) {
    static Witness witness;
    witness.compare(original,native);
}

bool compare_projected_hse_world(const at1::effect_author::Group &original,const at1::effect_author::Group &native,
                                 bool depth_tie) {
    static Witness witness;
    return witness.compare_projected_world(original,native,depth_tie);
}
