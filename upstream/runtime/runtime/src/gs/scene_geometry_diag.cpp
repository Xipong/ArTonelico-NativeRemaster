#include "scene_geometry_diag.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/memory.hpp"
#include "ps2/scratch_revision.hpp"
#include "ps2/system.hpp"
#include <cstring>

namespace ps2::at1_scene_geometry::diagnostic {
namespace scene=gs::authored_scene;
namespace {
struct Pending {
    Work work;
    std::array<scratch_revision::LaneSnapshot, (16+48*10)/8> lanes;
};
thread_local std::array<std::optional<Pending>,8> pending;
thread_local bool armed=false;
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
    if (!f.size || f.size>f.bytes.size() || (f.size&15) ||
        (f.bank!=kScratchpadBase && f.bank!=kScratchpadBase+8192u) || f.offset+f.size>8192) return;
    const auto live=work.target.stamp;
    for (auto &p:pending) {
        if (p && (p->work.target.stamp!=live ||
            !scratch_revision::matches64(p->lanes[0]))) p.reset();
    }
    for (auto &p:pending) if (!p) {
        p.emplace(Pending{std::move(work),{}});
        const auto &fan=p->work.old;
        for (unsigned i=0;i<fan.size/8;++i)
            p->lanes[i]=scratch_revision::snapshot64(fan.bank-kScratchpadBase+fan.offset+8*i);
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
    return armed && qwc && qwc<=512 && (data==g_spr || data==g_spr+8192);
}
std::optional<Trailer> collect(const std::uint8_t *data,std::uint32_t qwc) noexcept {
    if (!scratch(data,qwc)) return {};
    const auto bank=kScratchpadBase+(data==g_spr?0:8192);
    const auto stamp=scene::source_stamp(frame_count());
    std::optional<Trailer> selected;
    for (auto &p:pending) if (p && p->work.old.bank==bank) {
        auto &work=p->work;
        const auto &f=work.old;
        // A bank transfer retires all its candidates whether published or not.
        if (!selected && work.target.stamp==stamp && f.offset+f.size<=qwc*16 &&
            std::memcmp(data+f.offset,f.bytes.data(),f.size)==0 &&
            std::ranges::all_of(std::span(p->lanes).first(f.size/8),scratch_revision::matches64)) {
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
