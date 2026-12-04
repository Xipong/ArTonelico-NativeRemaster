#include "at1_battle_commands.hpp"
#include <algorithm>
#include <cassert>

using Canvas = at1::native_ui::Canvas;

int main() {
    // A solid 24x24 square of ink reduces to 17x17 dense pixels in the
    // shipped 91x23 command slot. Move the ink around the incoming canvas
    // and vary its width. Each word must still start at the same left inset.
    constexpr std::uint32_t ink = 0x806c27d5;
    for (unsigned slot = 0; slot < 10; ++slot) {
        for (int blocks : {1, 2, 7, 19}) {
            auto render = [&](std::u32string_view caption, Canvas &canvas) {
                assert(caption == at1::battle_commands::captions[slot]);
                canvas.width = 128;
                canvas.height = 40;
                canvas.raster_scale = 4;
                const int stride = int(canvas.width) * 4;
                canvas.rgba.assign(stride * canvas.height * 4, 0);
                for (int y = 0; y < 24; ++y) {
                    const auto start = canvas.rgba.begin() + (y + slot + 4) * stride + slot + 3;
                    std::fill_n(start, 24 * blocks, ink);
                }
                return true;
            };
            Canvas out;
            assert(at1::battle_commands::prepare(slot, render, out));
            assert(out.width == 91 && out.height == 23 && out.raster_scale == 4);
            assert(at1::native_ui::valid(out));
            for (int y = 0; y < 92; ++y) {
                for (int x = 0; x < 364; ++x) {
                    const bool inside = x >= 2 && x < 2 + 17 * blocks && y >= 37 && y < 54;
                    assert(out.rgba[y * 364 + x] == (inside ? ink : 0u));
                }
            }
        }
    }
    Canvas out;
    out.width = 42;
    out.rgba = {123};
    auto oversized = [&](std::u32string_view, Canvas &c) {
        c.width = 136;
        c.height = 40;
        c.raster_scale = 4;
        c.rgba.assign(544 * 160, 0);
        std::fill_n(c.rgba.begin(), 535, ink);
        return true;
    };
    auto missing = [](std::u32string_view, Canvas &) { return false; };
    assert(!at1::battle_commands::prepare(0, oversized, out));
    assert(!at1::battle_commands::prepare(0, missing, out));
    assert(!at1::battle_commands::prepare(10, missing, out));
    assert(out.width == 42 && out.rgba == std::vector<std::uint32_t>{123});
}
