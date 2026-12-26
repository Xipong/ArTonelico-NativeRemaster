#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace at1::map_captions {
enum class Style { world, selected, town };

// The two world-map tables use the same destination index. A column fits
// thirteen 19px sprites in the normal sheet or twelve 21px selected sprites.
inline constexpr std::array<std::u32string_view,28> world_names{
    U"Деревня Карулу", U"Лес Челло", U"Лес Виола", U"Шестиуг. плита",
    U"Поющий холм", U"Немо", U"Крыло воспоминаний", U"Руины Скварта",
    U"Плазма Белл", U"Ястребиный След", U"Воздушный причал", U"Светлячковый пер.",
    U"Террасные поля", U"Плита Сильва", U"Им-Фэна", U"Сильвахорн",
    U"Кресцент Хроникл", U"Ионная плита", U"Галерея созвучий", U"Инферия",
    U"Ледяное Око", U"Силовой разъём", U"Платина", U"Драконье гнездо",
    U"Плита Бласт", U"Обсерватория", U"Призматический сад", U"Реинкарнация"
};
inline constexpr std::array<std::u32string_view,5> town_names{
    U"Светлячковый переулок", U"Карулу", U"Немо", U"Им-Фэна", U"Платина"
};
inline constexpr std::array<unsigned,5> town_v{0,68,34,102,136};

// Coordinates in the town's 206 x 50 backing sprite, before projection.
// The medallion and the sloped end leave a rectangular writing area on
// the lower rail. The 168 x 34 cells in TOWNMAP2 include Japanese padding.
struct Box { int x,y; unsigned width,height; };
inline constexpr Box town_title{64,16,124,31};
inline constexpr std::uint32_t town_plate_sprite=0x41453c;

struct Widget {
    std::uint32_t address, list, sprites, caller;
    int x,y,loop_index;
    Style style;
};
// 2CEE10 installs the normal/selected world-map owners. 2D1D04 installs
// the town title owner. Both use 11E3D4 -> 11E444 -> 119060 -> 1163B0.
inline constexpr std::array<Widget,6> widgets{{
    {0x428fd0,0x428fa0,0x4147e8,0x2cfa1c,43,12,0,Style::world},
    {0x429090,0x429030,0x414a30,0x2cfa1c,12,-3,1,Style::selected},
    {0x4292d0,0x429270,0x414a30,0x2cfa1c,12,-3,2,Style::selected},
    {0x429150,0x4290f0,0x414a30,0x2cfa1c,12,-3,3,Style::selected},
    {0x429210,0x4291b0,0x414a30,0x2cfa1c,12,-3,4,Style::selected},
    {0x428e50,0x428e20,0x4145a0,0x2d24b0,16,3,-1,Style::town}
}};
inline constexpr const Widget *widget(std::uint32_t address) {
    for (const auto &value : widgets)
        if (value.address==address) return &value;
    return nullptr;
}

struct Caption {
    std::u32string_view name;
    unsigned texture, u, v, width, height, exponent;
    std::uint32_t sprite;
};
inline constexpr Caption caption(const Widget &w, unsigned index) {
    const auto sprite=w.sprites+20u*index;
    if (w.style==Style::town) {
        if (index>=town_names.size()) return {};
        return {town_names[index],23,0,town_v[index],168,34,8,sprite};
    }
    if (index>=world_names.size()) return {};
    const bool selected=w.style==Style::selected;
    const auto column=selected ? 12u : 13u;
    const auto height=selected ? 21u : 19u;
    const auto last=index>=2*column;
    return {world_names[index],(selected ? 94u : 92u)+unsigned(last),
            last ? 0u : (index/column)*128u,(index%column)*height,128,height,last ? 7u : 8u,sprite};
}
}
