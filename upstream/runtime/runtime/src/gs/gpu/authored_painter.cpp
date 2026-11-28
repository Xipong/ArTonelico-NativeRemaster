#include "hwdraw.hpp"
#include "at1/wgpu_effect.hpp"
#include "at1/effect_trig.hpp"

#include <exception>

namespace ps2::gs::gpu::hw {
namespace {
::at1::wgpu_scene::EffectRenderer authored_renderer;
}
bool authored_scene_init(WGPUDevice device,WGPUQueue queue) {
    return authored_renderer.init(device,queue,::at1::wgpu_scene::NearDepth::large,
        ::at1::wgpu_scene::Interpolation::enabled);
}
::at1::wgpu_scene::EffectRenderer &scene_motion_renderer() noexcept { return authored_renderer; }
void authored_scene_device_reset() {
    scene_motion_capture(false);
    scene_title_device_reset();
    authored_renderer.reset();
}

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
        std::shared_ptr<const Recording> resident=work;
        return scene_append(target.generation,std::move(work),[](WGPUCommandEncoder enc,std::span<const void *const> ordered) noexcept {
            static_assert(kSceneAuthoredLimit<=painter::EffectRenderer::max_recordings);
            std::array<const Recording *,kSceneAuthoredLimit> recordings;
            for (std::size_t i=0;i<ordered.size();++i) recordings[i]=static_cast<const Recording *>(ordered[i]);
            if (!authored_renderer.record_batch(enc,std::span(recordings).first(ordered.size()))) std::terminate();
        },depth,&group,std::move(resident));
    } catch (const std::bad_alloc &) { return false; }
}
} // namespace ps2::gs::gpu::hw
