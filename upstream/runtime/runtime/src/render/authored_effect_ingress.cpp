#include "at1_authored_effect_ingress.hpp"
#include "at1_effect_graph_cut.hpp"
#include "at1_effect_recipe_binding.hpp"
#include "authored_scene.hpp"
#include "ps2/system.hpp"
#include "at1_scene_source.hpp"
#include "../kernel.hpp"

namespace ps2::at1_authored_effect_ingress {

namespace {
using at1_effect_graph_cut::Author;
at1_effect_recipe_binding::detail::HseMotionActors hse_motion_actors;

}

Submission stage(const Cpu &cpu,Author author) {
    using namespace at1_effect_recipe_binding;
    if (!at1_effect_graph_cut::can_begin(cpu,author)) return {};
    const int guest=kernel::current_thread();
    if (guest<0 || kernel::in_handler()) return {};
    const auto frame=frame_count();
    const auto stamp=renderer::authored_scene::source_stamp(frame);
    if (!stamp.scene || !stamp.layout || !renderer::queue::producing()) return {};
    // Logical projection chart supplied by this authenticated retail camera
    // call family. The painter applies the destination's real aperture and
    // raster dimensions independently. Never infer them from GS VRAM.
    const SceneClip chart{{1728*16,1824*16,640,448},model::Scissor{0,0,639,447}};
    hse_motion_actors.synchronize(kernel::current_incarnation().machine);
    auto bound=bind_author(author,cpu,chart,assets::session(),&hse_motion_actors);
    if (!bound.value) return {};
    bound.value->time_ns=scene_source::source_time_ns(ps2::now(),ps2::kEeClock);
    bound.value->visual_epoch=scene_source::visual_epoch;
    auto receipt=renderer::authored_scene::publish_for_cutover(stamp,std::move(*bound.value));
    return {guest,frame,std::move(receipt)};
}

void hse_motion(const Cpu &cpu,HseMotionEvent event) noexcept {
    if (hse_motion_actors.synchronize(kernel::current_incarnation().machine)) hse_motion_actors.observe(cpu,event);
}

} // namespace ps2::at1_authored_effect_ingress
