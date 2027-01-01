#pragma once

// Retail map entry sets a private two-field period and exit restores the
// previous one. Only the EE owner reads these words, never the renderer.
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"

namespace ps2::world_map_timing {

inline constexpr unsigned owner_slot = 0x894fc0; // 2CECE8/2CEF64 publish/clear the map context.
inline constexpr unsigned graphics = 0xade9c0;
inline constexpr unsigned requested_fields = 72;
inline constexpr unsigned stock_fields = 2;

inline unsigned fields() noexcept {return ld32(graphics+requested_fields);}

// Older checkpoints can resume inside a one-field map loop. RAM contains
// the remaining movement, not a new map entry. Preserve its units until
// retail exit; changing only the quota would double the remaining duration.
namespace checkpoint {
inline bool one_field() noexcept {
    return ld32(owner_slot) && fields()==1;
}

inline unsigned camera_steps() noexcept { return one_field() ? 40 : 20; }

// The gradient stores packed 8-bit components. Keep the original integer
// fade on the original camera steps; the extra picture still emits the
// gradient, it just does not round and advance it a second time.
inline unsigned gradient_steps(unsigned remaining) noexcept {
    if (!one_field() || static_cast<std::int32_t>(remaining) <= 0) return remaining;
    return (remaining & 1u) ? remaining / 2 : 0;
}

inline std::uint32_t half_step(Cpu &c,std::uint32_t value) noexcept {
    auto flags=c.fcr31;
    return fp::ee::mul(flags,value,0x3f000000u);
}

inline void minimap_step(Cpu &c) noexcept {
    if(one_field())c.f[0]=half_step(c,c.f[0]);
}

inline void zoom_step(Cpu &c) noexcept {
    if(one_field())
        for(unsigned axis=0;axis<3;++axis)c.vu0.vf[5].w[axis]=half_step(c,c.vu0.vf[5].w[axis]);
}

inline void exit_fade_step(Cpu &c) noexcept {
    if(one_field()) {
        const auto rate=c.r[4].w[0]+28;
        st32(rate,half_step(c,ld32(rate)));
    }
}
} // namespace checkpoint
} // namespace ps2::world_map_timing
