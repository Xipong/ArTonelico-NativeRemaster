#pragma once
#include "at1_window_ui.hpp"
#include <utility>

namespace at1::encounter_hud_carry {
// Render-owner evidence from the original wrapper's authenticated XYZ3
// replacements. GS FRAME is in pages; DISPFB and native target use blocks.
struct Target {
    std::uint32_t bp{}, bw{}, psm{};
    bool operator==(const Target &) const = default;
    static constexpr Target frame(std::uint64_t word) noexcept {
        return {std::uint32_t(word & 0x1ffu) * 32u, std::uint32_t((word>>16)&0x3fu),
                std::uint32_t((word>>24)&0x3fu)};
    }
};

struct Retirement {
    std::uint64_t frame{}, epoch{};
    std::uint32_t owner{};
    ui_coordinates::DisplayMetrics display{};
    Target target{};
    unsigned count{};

    void observe(std::uint64_t source, std::uint64_t generation, std::uint32_t caller,
                 ui_coordinates::DisplayMetrics metrics,unsigned part,Target bank) noexcept {
        if (!source || !generation || !caller || !bank.bw ||
            part<1 || part>3 || !ui_coordinates::valid(metrics)) return;
        if (generation==epoch && source<frame) return;
        if (source!=frame || generation!=epoch) *this={source,generation,caller,metrics,bank,0};
        if (owner!=caller || display!=metrics || target!=bank || part!=count+1)
            count=4; // one malformed or competing roster poisons this source
        else ++count;
    }
    Retirement take(std::uint64_t sealed_frame) noexcept {
        if (frame>sealed_frame) return {};
        auto retired=std::exchange(*this,{});
        return retired.frame==sealed_frame ? retired : Retirement{};
    }
    bool authentic(const window_ui::Packet &packet,std::uint64_t active_epoch) const noexcept {
        return owner && count>=2 && count<=3 && count==packet.encounter_base_draws &&
            count<=packet.draws.size() && epoch==active_epoch &&
            frame==packet.frame && epoch==packet.owner_epoch && display==packet.space.display &&
            packet.layer==window_ui::Layer::hud;
    }
};
inline Retirement retirements;

// Authenticated H selected this exact opposite draw target. The next native
// field picture must scan it under the same timeline, camera and fitted chart.
struct Source {
    std::uint64_t frame{}, timeline{}, epoch{}, field{};
    ui_coordinates::DisplayMetrics display{};
    window_ui::FittedViewport fitted{};
    Target scanout{};
    bool field_visible{};
};
inline bool matches_fitted(window_ui::FittedViewport a,window_ui::FittedViewport b) noexcept {
    return a.x==b.x && a.y==b.y && a.width==b.width && a.height==b.height;
}
struct Lease {
    Source owner{};
    Target target{};
    bool valid() const noexcept {return owner.frame!=0;}
    bool applies(Source next,bool fresh_encounter) const noexcept {
        return valid() && !fresh_encounter && owner.field_visible && next.field_visible &&
            next.frame>owner.frame && next.frame-owner.frame==1 &&
            next.timeline==owner.timeline && next.epoch==owner.epoch &&
            owner.field && next.field==owner.field && next.scanout==target &&
            window_ui::same_display(owner.display,next.display) && matches_fitted(owner.fitted,next.fitted);
    }
};
inline Lease issue(const Source &source,const Retirement &r,const window_ui::Packet &packet) noexcept {
    // Timeline zero is the initial live source timeline. The frame and
    // authenticated HUD epoch distinguish this lease from an empty one.
    if (!source.frame || !source.field_visible || !source.field ||
        source.frame!=r.frame || source.display!=r.display ||
        source.scanout.bp==r.target.bp || source.scanout.bw!=r.target.bw || source.scanout.psm!=r.target.psm ||
        !r.authentic(packet,source.epoch)) return {};
    return {source,r.target};
}
}
