#include "hwdraw.hpp"
#include "at1/wgpu_effect.hpp"
#include "at1/effect_trig.hpp"
#ifdef AT1_NATIVE_MODEL_SHADOW
#include "model_picture_evidence.hpp"
#include <cstdlib>
#include <cstring>
#endif

#include <exception>

namespace ps2::gs::gpu::hw {
namespace {
::at1::wgpu_scene::EffectRenderer authored_renderer;
#ifdef AT1_HSE_SHADOW
struct ShadowTarget {
    ::at1::wgpu_scene::EffectRenderer renderer;
    WGPUDevice device{};
    WGPUQueue queue{};
    WGPUTexture color{},depth{};
    WGPUTextureView cv{},dv{};
    std::uint32_t w{},h{};
    std::uint64_t source{},layout{};
    void release() noexcept {
        if (cv) wgpuTextureViewRelease(cv);
        if (dv) wgpuTextureViewRelease(dv);
        if (color) wgpuTextureRelease(color);
        if (depth) wgpuTextureRelease(depth);
        cv={}; dv={}; color={}; depth={}; w=h=0; source=layout=0;
    }
    bool ensure(std::uint32_t width,std::uint32_t height) {
        if (width==w && height==h && cv && dv) return true;
        release();
        auto d=WGPU_TEXTURE_DESCRIPTOR_INIT;
        d.size={width,height,1};
        d.usage=WGPUTextureUsage_RenderAttachment;
        d.format=::at1::wgpu_scene::Painter::color_format;
        color=wgpuDeviceCreateTexture(device,&d);
        d.format=::at1::wgpu_scene::Painter::depth_format;
        depth=wgpuDeviceCreateTexture(device,&d);
        if (color) cv=wgpuTextureCreateView(color,nullptr);
        if (depth) dv=wgpuTextureCreateView(depth,nullptr);
        w=width; h=height;
        return cv && dv;
    }
} gs_shadow, model_preview; // private targets never share depth or color
#endif
#ifdef AT1_NATIVE_MODEL_SHADOW
ModelShadowMotion model_shadow;
#endif
}
bool authored_scene_init(WGPUDevice device,WGPUQueue queue) {
#ifdef AT1_HSE_SHADOW
    for (auto *shadow : {&gs_shadow,&model_preview}) {
        shadow->device=device;
        shadow->queue=queue;
    }
#endif
    return authored_renderer.init(device,queue,::at1::wgpu_scene::NearDepth::large,
        ::at1::wgpu_scene::Interpolation::enabled);
}
const ::at1::wgpu_scene::EffectRenderer &scene_motion_renderer() noexcept { return authored_renderer; }
void authored_scene_device_reset() {
    scene_motion_capture(false);
    scene_title_device_reset();
#ifdef AT1_NATIVE_MODEL_SHADOW
    model_shadow.reset();
#endif
#ifdef AT1_HSE_SHADOW
    for (auto *shadow : {&gs_shadow,&model_preview}) {
        shadow->release();
        shadow->renderer.reset();
        shadow->device=nullptr;
        shadow->queue=nullptr;
    }
#endif
    authored_renderer.reset();
}

#ifdef AT1_HSE_SHADOW
bool draw_authored_shadow(const ::at1::effect_author::Group &group,std::uint64_t source,std::uint64_t layout,
                          ShadowDepth convention) {
    using ::at1::wgpu_scene::NearDepth;
    const bool near_small=convention==ShadowDepth::preview;
    auto &shadow=near_small ? model_preview : gs_shadow;
    auto &renderer=near_small ? shadow.renderer : authored_renderer;
    if (!source || !layout || !shadow.device || !shadow.queue ||
        group.surfaces.size()!=1 || group.passes.empty()) return false;
    const auto &clip=group.surfaces.front().clip;
    if (!clip.width || !clip.height || clip.width>2048 || clip.height>2048 || !shadow.ensure(clip.width,clip.height)) return false;
    try {
        // The private attachment has no scanout, VRAM alias, upload mirror,
        // or GS reader. Native groups accumulate in author order until the
        // next source/layout boundary. Do not flush or borrow the main scene.
        // The diagnostic model uses small-near clip Z, unlike the GS target.
        // Initialize that pipeline lazily and never reinterpret live depth.
        if (near_small && !renderer.init(shadow.device,shadow.queue,NearDepth::small)) return false;
        const auto work=renderer.prepare(group,{shadow.cv,shadow.dv,nullptr,shadow.w,shadow.h,0xffffffu,1.f},{0,255,255});
        if (!work) return false;
        const auto encoder=wgpuDeviceCreateCommandEncoder(shadow.device,nullptr);
        if (!encoder) return false;
        if (source!=shadow.source || layout!=shadow.layout) {
            // Surface zero is already initialized by the target owner in the
            // authored graph. Clear our private attachments at that boundary.
            auto color=WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            color.view=shadow.cv; color.loadOp=WGPULoadOp_Clear; color.storeOp=WGPUStoreOp_Store;
            auto depth=WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            depth.view=shadow.dv; depth.depthLoadOp=WGPULoadOp_Clear; depth.depthStoreOp=WGPUStoreOp_Store;
            depth.depthClearValue=near_small ? 1.f : 0.f;
            auto desc=WGPU_RENDER_PASS_DESCRIPTOR_INIT;
            desc.colorAttachmentCount=1; desc.colorAttachments=&color; desc.depthStencilAttachment=&depth;
            const auto clear=wgpuCommandEncoderBeginRenderPass(encoder,&desc);
            if (!clear) { wgpuCommandEncoderRelease(encoder); return false; }
            wgpuRenderPassEncoderEnd(clear);
            wgpuRenderPassEncoderRelease(clear);
        }
        const auto recorded=renderer.record(encoder,*work);
        const auto cmd=recorded ? wgpuCommandEncoderFinish(encoder,nullptr) : nullptr;
        wgpuCommandEncoderRelease(encoder);
        if (!cmd) return false;
        wgpuQueueSubmit(shadow.queue,1,&cmd);
        wgpuCommandBufferRelease(cmd);
        shadow.source=source; shadow.layout=layout;
        return true;
    } catch (const std::bad_alloc &) { return false; }
}
#endif

#ifdef AT1_NATIVE_MODEL_SHADOW
bool model_motion_enabled() {
    static const bool enabled=[] {
        const auto *value=std::getenv("AT1_MODEL_MOTION_SHADOW");
        return value && std::strcmp(value,"1")==0;
    }();
    return enabled;
}

bool stage_model_motion(::at1::scene_transport::Stamp stamp,const at1_native_model_ingress::PoseWitness &pose,
                        std::int64_t time_ns,const ::at1::effect_author::Group &group) {
    return model_shadow.stage(stamp,pose,time_ns,group);
}

void reject_model_motion() noexcept {
    model_shadow.reject();
}

void reset_model_motion() noexcept {
    model_shadow.reset();
}

void seal_model_motion(::at1::scene_transport::Stamp stamp,std::uint64_t picture) noexcept {
    model_shadow.seal(stamp,picture);
}

void finish_model_picture() noexcept {
    model_shadow.finish_picture();
}

std::optional<PictureModelPose> take_model_motion(
        std::uint64_t picture,std::uint64_t layout,std::uint64_t current_bank) noexcept {
    return model_shadow.take(picture,layout,current_bank);
}
#endif

bool append_authored_scene(const SceneAttachment &target,const ::at1::effect_author::Group &group) {
    namespace painter = ::at1::wgpu_scene;
    if (group.surfaces.empty()) return false;
    const auto &clip=group.surfaces.front().clip;
    if (!target.generation || clip.width!=target.logical_w || clip.height!=target.logical_h) return false;

    using Recording = painter::EffectRenderer::Recording;
    try {

        std::shared_ptr<Recording> work=authored_renderer.prepare(group,
            {target.color,target.depth,nullptr,target.width,target.height,0xffffffu,target.x_scale},{0,255,255},
            ::at1::effect_trig::source);
        if (!work) return false;
        const auto depth=work->writes_scene_depth() ? SceneDepthAccess::may_write : SceneDepthAccess::read_only;
        return scene_append(target.generation,std::move(work),[](WGPUCommandEncoder enc,std::span<const void *const> ordered) noexcept {
            static_assert(kSceneAuthoredLimit<=painter::EffectRenderer::max_recordings);
            std::array<const Recording *,kSceneAuthoredLimit> recordings;
            for (std::size_t i=0;i<ordered.size();++i) recordings[i]=static_cast<const Recording *>(ordered[i]);
            if (!authored_renderer.record_batch(enc,std::span(recordings).first(ordered.size()))) std::terminate();
        },depth,&group);
    } catch (const std::bad_alloc &) { return false; }
}
} // namespace ps2::gs::gpu::hw
