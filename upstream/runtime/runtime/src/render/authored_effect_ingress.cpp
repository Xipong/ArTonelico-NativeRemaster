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

template<Author SourceAuthor> Submission stage(const Cpu &cpu) {
    using namespace at1_effect_recipe_binding;
    if (!at1_effect_graph_cut::can_begin(cpu,SourceAuthor)) return {};
    const int guest=kernel::current_thread();
    if (guest<0 || kernel::in_handler()) return {};
    const auto frame=frame_count();
    const auto stamp=renderer::authored_scene::source_stamp(frame);
    if (!stamp.scene || !stamp.layout || renderer::queue::role()!=renderer::queue::Role::Emulation || !renderer::queue::active()) return {};
    // Logical projection chart supplied by this authenticated retail camera
    // call family. The painter applies the destination's real aperture and
    // raster dimensions independently. Never infer them from GS VRAM.
    const SceneClip chart{{1728*16,1824*16,640,448},model::Scissor{0,0,639,447}};
    hse_motion_actors.synchronize(kernel::current_incarnation().machine);
    auto bound=[&] {
        if constexpr (SourceAuthor==Author::mode5) return bind_mode5(cpu,chart,assets::session(),&hse_motion_actors);
        else if constexpr (SourceAuthor==Author::plain) return bind_plain(cpu,chart,assets::session(),&hse_motion_actors);
        else if constexpr (SourceAuthor==Author::layered) return bind_layered(cpu,chart,assets::session(),&hse_motion_actors);
        else return bind_wave(cpu,chart,assets::session(),&hse_motion_actors);
    }();
    if (!bound.value) return {};
    bound.value->group.time_ns=scene_source::source_time_ns(ps2::now(),ps2::kEeClock);
    bound.value->group.visual_epoch=scene_source::visual_epoch;
    auto receipt=renderer::authored_scene::publish_for_cutover(stamp,std::move(bound.value->group));
    return {guest,frame,std::move(receipt)};
}
}

void hse_motion(const Cpu &cpu,HseMotionEvent event) noexcept {
    if (hse_motion_actors.synchronize(kernel::current_incarnation().machine)) hse_motion_actors.observe(cpu,event);
}

Submission stage_wave(const Cpu &cpu) { return stage<Author::wave>(cpu); }
Submission stage_mode5(const Cpu &cpu) { return stage<Author::mode5>(cpu); }
Submission stage_plain(const Cpu &cpu) { return stage<Author::plain>(cpu); }
Submission stage_layered(const Cpu &cpu) { return stage<Author::layered>(cpu); }

} // namespace ps2::at1_authored_effect_ingress
