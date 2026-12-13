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
// First page of the battle results: the title uses result position +4,
// the money label uses the money panel position +68. Amount/unit are separate.
struct Summary {
    Owner owner;
    Slot slot;
    unsigned call, position;
    int x,y;
    std::u32string_view text;
};
inline constexpr std::array<Summary,2> summary{{
    {{0x4a3c18,0x49e180,797,8,8},{0,0,228,24},0x322de8,4,54,-6,U"Итоги боя"},
    {{0x4a3e28,0x49e6d4,796,8,7},{0,38,68,23},0x322e20,68,17,10,U"Деньги"},
}};

inline constexpr std::uint64_t native_image=0xca11000000000000ull;
}
