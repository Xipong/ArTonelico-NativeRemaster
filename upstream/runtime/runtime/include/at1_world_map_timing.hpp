#pragma once

// The map enters with a private picture period and restores the previous one
// on exit. Only its owned camera and overlay steps use the faster period;
// do not change the EE clock, the controller timeline or other scenes.
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"

namespace ps2::world_map_timing {

inline constexpr unsigned owner_slot = 0x894fc0; // 2CECE8/2CEF64 publish/clear the map context.
inline constexpr unsigned graphics = 0xade9c0;
inline constexpr unsigned requested_fields = 72;
inline constexpr unsigned stock_fields = 2;
inline constexpr unsigned native_fields = 1;

inline unsigned picture_period(bool enabled) noexcept {
    return enabled ? native_fields : stock_fields;
}

inline unsigned picture_period() {
    // Opt in before entering the map. A loaded checkpoint already owns its
    // period and must finish its in-flight camera move at that same rate.
    static const auto fast=os::env("AT1_EXPERIMENTAL_MAP_60")=="1";
    return picture_period(fast);
}

// The ordinary two-field map interpolates its render camera. Preserve
// the independent, explicitly authored fast-mode experiment unless the
// user asks for both. Do not read the EE's period on a rendering thread.
inline bool interpolate_camera(unsigned fields) {
    static const auto mode=os::env("AT1_EXPERIMENTAL_MAP_INTERPOLATION");
    return mode=="1" || (mode.empty() && fields==stock_fields);
}

inline unsigned fields() noexcept {return ld32(graphics+requested_fields);}

inline bool active() noexcept {
    return ld32(owner_slot) && fields()==native_fields;
}

inline unsigned camera_steps() noexcept { return active() ? 40 : 20; }

// The gradient stores packed 8-bit components. Keep the original integer
// fade on the original camera steps; the extra picture still emits the
// gradient, it just does not round and advance it a second time.
inline unsigned gradient_steps(unsigned remaining) noexcept {
    if (!active() || static_cast<std::int32_t>(remaining) <= 0) return remaining;
    return (remaining & 1u) ? remaining / 2 : 0;
}

inline std::uint32_t half_step(Cpu &c,std::uint32_t value) noexcept {
    auto flags=c.fcr31;
    return fp::ee::mul(flags,value,0x3f000000u);
}

inline void minimap_step(Cpu &c) noexcept {
    if(active())c.f[0]=half_step(c,c.f[0]);
}

inline void zoom_step(Cpu &c) noexcept {
    if(active())
        for(unsigned axis=0;axis<3;++axis)c.vu0.vf[5].w[axis]=half_step(c,c.vu0.vf[5].w[axis]);
}

inline void exit_fade_step(Cpu &c) noexcept {
    if(active()) {
        const auto rate=c.r[4].w[0]+28;
        st32(rate,half_step(c,ld32(rate)));
    }
}

}
