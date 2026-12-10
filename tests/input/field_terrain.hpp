#pragma once

#include "at1_field_collision_source.hpp"
#include "field_cpu.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iostream>
#include <optional>
#include <string_view>

using namespace ps2;

static void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

namespace terrain {
using namespace at1::field_grid;

constexpr auto Map = kActiveField;
constexpr unsigned Cells = 0x1600000;
constexpr unsigned Stack = 0x1B00000, Return = 0x100100;

template<unsigned Width>
void initialize_map() {
    st32(Map, 1 | (Width << 16) | (Width << 24));
    st32(Map + 12, Cells);
}

template<unsigned Width>
void set_cell(unsigned x, unsigned z, std::initializer_list<Record> layers) {
    constexpr unsigned Records = Cells + Width * Width * 8;
    const unsigned i = z * Width + x;
    const unsigned cell = Cells + 8 * i;
    unsigned entry = Records + 24 * i;
    st8(cell, static_cast<std::uint8_t>(layers.size()));
    st32(cell+4, entry);
    for (const auto& layer : layers) {
        st8(entry++, layer.tag);
        st8(entry++, layer.height0);
        st8(entry++, layer.height1);
    }
}

Cpu cpu(unsigned budget = 100000) {
    Cpu c{};
    c.budget = budget;
    c.r[4].w[0] = Map;
    c.r[29].w[0] = Stack;
    c.r[31].w[0] = Return;
    return c;
}
}
