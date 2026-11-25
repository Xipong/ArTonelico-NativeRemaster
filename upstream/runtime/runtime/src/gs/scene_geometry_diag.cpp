#include "scene_geometry_diag.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include <cstring>

namespace ps2::at1_scene_geometry::diagnostic {
namespace scene=gs::authored_scene;
namespace {
thread_local std::array<std::optional<Work>,8> pending;
thread_local bool armed=false;
struct Handoff { std::uint32_t bank{}, qwc{}; };
thread_local Handoff attempted;
void abandon_attempt() noexcept {
    const auto previous=std::exchange(attempted,{});
    for (auto &p:pending) if (p && p->old.bank==previous.bank) p.reset();
}
std::uint32_t scratch_bank(const std::uint8_t *data) noexcept {
    if (data==g_spr) return kScratchpadBase;
    if (data==g_spr+8192) return kScratchpadBase+8192;
    return 0;
}
bool same_lease(const Work &work) noexcept {
    if (work.group.images.size()!=1) return false;
    const auto *image=std::get_if<assets::Image>(&work.group.images.front().pixels);
    return image && *image && assets::session().lookup(work.version)==*image;
}
std::optional<Binding> bind(void *, const Source &src) noexcept {
    if (src.writer!=Writer::clipped_fan) return {};
    const auto stamp=scene::source_stamp(frame_count());
    const auto lease=assets::session().lookup(src.image);
    if (!stamp || !lease || src.rgba[3]>128) return {};
    const auto mat=author::Material::from_alpha128_tint(src.rgba,author::Material::Blend::source_over);
    return Binding{*lease,{stamp},1,{1728*16,1824*16,640,448},0xffffff,mat,false};
}
void offer(void *, Work &&work) noexcept {
    const auto &f=work.old;
    if (!f.size) return;
    abandon_attempt();
    const auto live=work.target.stamp;
    for (auto &p:pending) {
        if (p && (p->target.stamp!=live ||
            !scratch_revision::matches64(p->old.lanes[0]))) p.reset();
    }
    for (auto &p:pending) if (!p) {
        p.emplace(std::move(work));
        return;
    }
}
}
const Hooks *hooks() noexcept {
    static const bool on=[] {
        const char *val=std::getenv("AT1_ENABLE_SCENE_GEOMETRY");
        return val && std::string_view(val)=="1";
    }();
    static const Hooks owner{nullptr,bind,offer};
    armed=on && gs::queue::role()==gs::queue::Role::Emulation && gs::queue::active() &&
        tail_trace::includes(frame_count());
    return armed ? &owner : nullptr;
}
bool scratch(const std::uint8_t *data,std::uint32_t qwc) noexcept {
    // This is called at the original Path3 handoff before the borrowable
    // boundary check. A held/busy first handoff may bypass collect(); it
    // still retires those offers before any later transfer can claim them.
    if (!armed) return false;
    abandon_attempt();
    const auto bank=scratch_bank(data);
    if (!bank || !qwc || qwc>512) return false;
    if (!std::ranges::any_of(pending,[=](const auto &p){ return p && p->old.bank==bank; })) return false;
    attempted={bank,qwc};
    return true;
}
std::optional<Trailer> collect(const std::uint8_t *data,std::uint32_t qwc) noexcept {
    const auto bank=scratch_bank(data);
    if (!armed || !attempted.bank || attempted.bank!=bank || attempted.qwc!=qwc) {
        abandon_attempt();
        return {};
    }
    attempted={};
    const auto stamp=scene::source_stamp(frame_count());
    std::optional<Trailer> selected;
    for (auto &p:pending) if (p && p->old.bank==bank) {
        auto &work=*p;
        const auto &f=work.old;
        // A bank transfer retires all its candidates whether published or not.
        if (!selected && work.target.stamp==stamp && f.matches_transfer({data,qwc*16u}) && same_lease(work)) {
            Trailer m;
            m.offset=f.offset; m.bytes=f.size; m.bank=bank;
            m.scene=stamp.scene; m.layout=stamp.layout;
            std::memcpy(&m.image_version,work.version.version.data(),sizeof m.image_version);
            m.expected_exec=(f.size-16)/48-2;
            const auto outcome=scene::commands.try_publish(stamp,std::move(work.group),[&](const auto &ticket) noexcept {
                m.ticket=ticket; selected=m; return true;
            });
            (void)outcome;
        }
        p.reset();
    }
    return selected;
}
void discard(Trailer trailer) noexcept {
    const scene::Command retire{trailer.ticket};
    gs::queue::post(gs::queue::kAuthoredScene,1,0,&retire,sizeof retire);
}
} // namespace ps2::at1_scene_geometry::diagnostic
