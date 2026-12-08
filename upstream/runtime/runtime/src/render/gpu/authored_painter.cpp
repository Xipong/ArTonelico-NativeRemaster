#include "hwdraw.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "at1/vulkan_effect.hpp"
#include "at1/effect_trig.hpp"


namespace ps2::renderer::gpu::hw {
namespace {
::at1::vulkan_scene::EffectRenderer authored_renderer;
}
bool authored_scene_init(At1VkDevice device) {
    return authored_renderer.init(device,::at1::vulkan_scene::NearDepth::large);
}
::at1::vulkan_scene::EffectRenderer &visual_effect_renderer() noexcept { return authored_renderer; }
void authored_scene_device_reset() {
    scene_visual_reset();
    authored_renderer.reset();
}

namespace {
using Group=::at1::effect_author::Group;
using EffectRenderer=::at1::vulkan_scene::EffectRenderer;

bool admits_target(const SceneAttachment &target,const Group &group) {
    if(group.surfaces.empty())return false;
    const auto &clip=group.surfaces.front().clip;
    return clip.width==target.logical_w && clip.height==target.logical_h &&
        scene_accepts_authored(target.generation);
}
::at1::vulkan_scene::EffectTarget effect_target(const SceneAttachment &target) {
    return {target.color,target.depth,nullptr,target.width,target.height,0xffffffu,target.x_scale};
}
bool append_recording(const SceneAttachment &target,const Group &group,
                      std::shared_ptr<EffectRenderer::Recording> work) {
    if(!work)return false;
    const auto depth=work->writes_scene_depth() ? SceneDepthAccess::may_write : SceneDepthAccess::read_only;
    return scene_append(target.generation,{},{},depth,&group,std::move(work));
}
}

bool append_authored_scene(const SceneAttachment &target,const Group &group) {
    if(!admits_target(target,group))return false;
    try {
        return append_recording(target,group,authored_renderer.prepare(group,effect_target(target),
            {0,255,255},::at1::effect_trig::source));
    } catch (const std::bad_alloc &) { return false; }
}

bool append_authored_scene(const SceneAttachment &target,Group &&group,std::uint64_t source,std::uint64_t ticket) {
    const bool trace=hitch_history::enabled();
    if(!admits_target(target,group)) {
        if(trace) hitch_history::mark("hse-admission-invalid-target","graphics",source,ticket,target.generation);
        return false;
    }
    try {
        // The FIFO already owns the exact vectors. Move them into the
        // immutable plan used for both the first draw and visual history.
        std::shared_ptr<const Group> lease;
        auto work=[&] {
            const hitch_history::Scope prepare(trace ? "hse-admission-prepare" : nullptr,"graphics",
                source,ticket,target.generation);
            lease=std::make_shared<const Group>(std::move(group));
            return authored_renderer.prepare_owned(lease,effect_target(target),{0,255,255},::at1::effect_trig::source);
        }();
        if(!work) {
            if(trace) hitch_history::mark("hse-admission-prepare-refused","graphics",source,ticket,target.generation);
            return false;
        }
        const hitch_history::Scope append(trace ? "hse-admission-append" : nullptr,"graphics",
            source,ticket,target.generation);
        return append_recording(target,*lease,std::move(work));
    } catch (const std::bad_alloc &) {
        if(trace) hitch_history::mark("hse-admission-allocation-refused","graphics",source,ticket,target.generation);
        return false;
    }
}
} // namespace ps2::renderer::gpu::hw
