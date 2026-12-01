#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace at1::result_captions {
struct Slot { unsigned u,v,width,height; };
struct Owner { unsigned widget, sprites, texture, tw, th; };
// 322ef0 draws the eight party-result name slots in the 4a3c78 list.
inline constexpr Owner names{0x4a3d08,0x49e530,795,8,7};
inline constexpr std::array<Slot,8> name_slots{{
    {0,0,77,19}, {0,19,58,19}, {0,38,58,19}, {0,57,78,19},
    {0,76,78,19}, {0,95,98,19}, {98,90,78,19}, {98,109,98,19}
}};
// 324948 draws the settled label. 3249ac draws the same widget through
// animation mode 3, with kind 39 temporarily set by 1809bc.
inline constexpr Owner recovery{0x4a7518,0x49e248,797,8,8};
inline constexpr Slot recovery_slot{146,141,49,18};
inline constexpr std::u32string_view recovery_text=U"Восст. 1";
inline constexpr std::uint64_t native_image=0xca11000000000000ull;
}
