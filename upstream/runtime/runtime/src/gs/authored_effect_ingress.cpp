#include "at1_authored_effect_ingress.hpp"
#include "at1_effect_graph_cut.hpp"
#include "at1_effect_recipe_binding.hpp"
#include "authored_scene.hpp"
#include "ps2/system.hpp"
#include "../kernel.hpp"

namespace ps2::at1_authored_effect_ingress {

namespace {
using at1_effect_graph_cut::Author;

template<Author SourceAuthor> bool stage(const Cpu &cpu) noexcept {
    using namespace at1_effect_recipe_binding;
    if (!at1_effect_graph_cut::can_begin(cpu,SourceAuthor)) return false;
    const int guest=kernel::current_thread();
    if (guest<0 || kernel::in_handler()) return false;
    const auto frame=frame_count();
    const auto stamp=gs::authored_scene::source_stamp(frame);
    if (!stamp.scene || !stamp.layout || gs::queue::role()!=gs::queue::Role::Emulation || !gs::queue::active()) return false;
    // Logical projection chart supplied by this authenticated retail camera
    // call family. The painter applies the destination's real aperture and
    // raster dimensions independently. Never infer them from GS VRAM.
    const SceneClip chart{{1728*16,1824*16,640,448},model::Scissor{0,0,639,447}};
    recipe::ProjectionBatch projection{};
    auto bound=[&] {
        if constexpr (SourceAuthor==Author::mode5) return bind_mode5(cpu,chart,assets::session(),&projection);
        else if constexpr (SourceAuthor==Author::plain) return bind_plain(cpu,chart,assets::session(),&projection);
        else if constexpr (SourceAuthor==Author::layered) return bind_layered(cpu,chart,assets::session(),&projection);
        else if constexpr (SourceAuthor==Author::external) return bind_external(cpu,chart,assets::session(),&projection);
        else if constexpr (SourceAuthor==Author::offset) return bind_offset(cpu,chart,assets::session(),&projection);
        else return bind_wave(cpu,chart,assets::session(),&projection);
    }();
    if (!bound.value) return false;
    if (!gs::authored_scene::stage_for_cutover(stamp,std::move(bound.value->group))) return false;
    at1_effect_graph_cut::stage_guest(guest,frame,std::move(projection));
    return true;
}
}

bool stage_wave(const Cpu &cpu) noexcept { return stage<Author::wave>(cpu); }
bool stage_mode5(const Cpu &cpu) noexcept { return stage<Author::mode5>(cpu); }
bool stage_plain(const Cpu &cpu) noexcept { return stage<Author::plain>(cpu); }
bool stage_layered(const Cpu &cpu) noexcept { return stage<Author::layered>(cpu); }
bool stage_external(const Cpu &cpu) noexcept { return stage<Author::external>(cpu); }
bool stage_offset(const Cpu &cpu) noexcept { return stage<Author::offset>(cpu); }

} // namespace ps2::at1_authored_effect_ingress
