#pragma once
#ifdef AT1_HSE_SHADOW

#include "at1_hse_pose_transfer.hpp"
#include "at1_native_effect_assets.hpp"
#include "authored_scene.hpp"
#include "../kernel.hpp"
#include "ps2/system.hpp"
#include <cstdlib>
#include <string_view>

namespace ps2::at1_hse_shadow {
namespace transfer=at1_hse_pose_transfer;
namespace cut=at1_hse_pose_cut;
namespace scene=gs::authored_scene;

struct Author {
    scene::transport::Stamp stamp{};
    std::uint64_t invocation{};
    kernel::Incarnation identity{};
    transfer::Feed feed{this,read,at1_native_effect_assets::session()};

    static auto read(void *context,const Cpu &cpu) noexcept -> std::optional<cut::Source> {
        auto &self=*static_cast<Author *>(context);
        if (!self.stamp || self.invocation==UINT64_MAX || kernel::in_handler()) return {};
        const auto actor=cpu.r[4].d[0];
        // Explicit additive style, not an inherited paint setting. No trig
        // approximation: parts that need rotation are refused by bind_entry.
        if (!actor || actor>kRamSize-152 || ld8(static_cast<std::uint32_t>(actor)+131)!=3) return {};
        using Mat=::at1::effect_author::Material;
        const cut::binding::native::Scene shadow_policy{{1728*16,1824*16,640,448},
            ::at1::effect_author::Scissor{0,0,639,447},0xffffff,++self.invocation,{},
            {Mat::AlphaCompare::greater,0},{0,255,255},true,false};
        return cut::Source{self.stamp,shadow_policy};
    }
};
inline thread_local Author *author{};
inline bool enabled() noexcept {
    static const bool on=[] {
        const auto *value=std::getenv("AT1_ENABLE_HSE_SHADOW");
        return value && std::string_view(value)=="1";
    }();
    return on;
}

class Dispatch {
    std::optional<cut::Dispatch> dispatch_;
public:
    explicit Dispatch(Cpu &cpu) noexcept {
        if (!enabled() || !gs::queue::active() || gs::queue::role()!=gs::queue::Role::Emulation) return;
        static thread_local Author ee;
        author=&ee;
        const auto owner=kernel::current_incarnation();
        if (ee.identity.machine!=owner.machine || ee.identity.thread!=owner.thread) ee.feed.cancel();
        ee.identity=owner;
        ee.stamp=scene::source_stamp(frame_count());
        ee.feed.shadow_stamp(ee.stamp);
        dispatch_.emplace(ee.feed.session(),cpu,cut::Owner{owner.machine,owner.thread,kernel::in_handler()});
    }
};

inline void after_path3(std::uint32_t address,std::span<const std::uint8_t> bytes,bool ordinary) noexcept {
    if (!author) return;
    const auto flush=transfer::FlushSite::take(address,bytes.size(),ordinary);
    if (!flush.sequence) {
        // An earlier submission of our bytes can move the relevant position
        // even if nothing wrote to the bank between the two DMA requests.
        if (address<kRamSize) author->feed.wrote(address,bytes.size());
        return;
    }
    const auto identity=kernel::current_incarnation();
    if (flush.owner.machine!=identity.machine || flush.owner.guest!=identity.thread) {
        author->feed.cancel();
        return;
    }
    author->feed.handoff_shadow(flush,bytes,scene::offer_shadow);
}
} // namespace ps2::at1_hse_shadow
#endif
