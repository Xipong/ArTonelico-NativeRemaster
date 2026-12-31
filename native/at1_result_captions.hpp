#pragma once

#include "at1_battle_names.hpp"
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
// 1163b0 receives fixed-point positions directly. Only the item and magic
// headings go through 119060, which converts signed pixel offsets first.
enum class Panel { title, money, party, stats, items, grades, magic };
struct Caption {
    Panel panel;
    Owner owner;
    Slot slot;
    int x,y;
    std::u32string_view text;
    unsigned index{};
};
inline constexpr unsigned grade_stride=0x120, grade_count=4;
inline constexpr Owner singers{0x4a5238,0x49e6fc,796,8,7};
inline constexpr auto captions=std::to_array<Caption>({
    {Panel::title,{0x4a3c18,0x49e180,797,8,8},{0,0,228,24},54,-6,U"Итоги боя"},
    {Panel::money,{0x4a3e28,0x49e6d4,796,8,7},{0,38,68,23},17,10,U"Деньги"},
    {Panel::money,{0x4a3e88,0x49e648,795,8,7},{215,95,41,16},257,11,U"Лиф"},
    {Panel::party,{0x4a3d68,0x49e5d0,795,8,7},{89,0,34,17},246,15,U"опыт"},
    {Panel::stats,{0x4a3f48,0x49e620,795,8,7},{119,22,137,22},13,11,U"Очки погружения"},
    {Panel::stats,{0x4a3fd8,0x49e5e4,795,8,7},{67,22,52,22},16,50,U"Опыт"},
    {Panel::stats,{0x4a4008,0x49e684,796,8,7},{0,0,128,18},168,52,U"Бойцов:"},
    {Panel::stats,{0x4a40f8,0x49e60c,795,8,7},{92,44,164,29},16,85,U"Макс. урон"},
    {Panel::stats,{0x4a4158,0x49e698,796,8,7},{0,18,34,17},282,90,U"очк."},
    {Panel::stats,{0x4a4218,0x49e5f8,795,8,7},{123,0,133,22},16,120,U"Макс. заряд"},
    {Panel::stats,{0x4a4368,0x49e634,795,8,7},{192,73,64,22},150,159,U"Итого"},
    {Panel::items,{0x4a46c8,0x49e65c,795,8,7},{148,73,44,17},30,12,U"Добыча"},
    {Panel::grades,{0x4a47e8,0x49e670,795,8,7},{98,73,50,15},8,41,U"Ранг"},
    {Panel::magic,{0x4a5208,0x49e6e8,796,8,7},{128,0,60,23},30,12,U"Магия:"},
    {Panel::magic,singers,{128,23,77,25},98,10,battle_names::names[1],0},
    {Panel::magic,singers,{128,48,82,25},98,10,battle_names::names[2],1},
    {Panel::magic,singers,{128,73,110,25},98,10,battle_names::names[7],2},
});

inline constexpr std::uint64_t native_image=0xca11000000000000ull;
}
