#include "hwdraw.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "at1/vulkan_effect.hpp"
#include "at1/effect_trig.hpp"
#include <optional>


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
struct TapeAdmission {
    const SceneAttachment &target;
    const Group &group;
    bool trace;
    std::uint64_t source,ticket;
    bool reached_tape{};
    std::optional<hitch_history::Scope> prepare{};
    static bool take(void *opaque,std::shared_ptr<const EffectRenderer::Recording> work) {
        auto &admission=*static_cast<TapeAdmission *>(opaque);
        admission.reached_tape=true;
        admission.prepare.reset();
        const auto &target=admission.target;
        const hitch_history::Scope append(admission.trace ? "hse-admission-append" : nullptr,
            "graphics",admission.source,admission.ticket,target.generation);
        const auto depth=work->writes_scene_depth() ? SceneDepthAccess::may_write : SceneDepthAccess::read_only;
        return scene_append(target.generation,{},{},depth,&admission.group,std::move(work));
    }
};

bool admit(const SceneAttachment &target,std::shared_ptr<const Group> group,
           bool trace,std::uint64_t source,std::uint64_t ticket) {
    TapeAdmission admission{target,*group,trace,source,ticket};
    admission.prepare.emplace(trace ? "hse-admission-prepare" : nullptr,"graphics",
        source,ticket,target.generation);
    const auto accepted=authored_renderer.admit_owned(std::move(group),effect_target(target),
        {0,255,255},::at1::effect_trig::source,TapeAdmission::take,&admission);
    if(!accepted && trace) hitch_history::mark(admission.reached_tape ? "hse-admission-append-refused" :
        "hse-admission-prepare-refused","graphics",source,ticket,target.generation);
    return accepted;
}
}

bool append_authored_scene(const SceneAttachment &target,const Group &group) {
    if(!admits_target(target,group))return false;
    try {
        return admit(target,std::make_shared<const Group>(group),false,0,0);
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
        return admit(target,std::make_shared<const Group>(std::move(group)),trace,source,ticket);
    } catch (const std::bad_alloc &) {
        if(trace) hitch_history::mark("hse-admission-allocation-refused","graphics",source,ticket,target.generation);
        return false;
    }
}
} // namespace ps2::renderer::gpu::hw
