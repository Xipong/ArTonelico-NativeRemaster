#include "at1_pc_caption_font.hpp"
#include <cassert>
#include <iostream>
#include <random>
#include <vector>

namespace {
struct Dense {
    int x{}, y{}, advance = 6144;
    unsigned width{}, height{};
    std::vector<std::uint8_t> alpha;
};

using at1::native_ui::Glyph;
using at1::pc_caption_font::convert;

unsigned sample(const Dense &source, int x, int y) {
    x -= 8;
    y -= 76 + source.y;
    if (x < 0 || y < 0 || unsigned(x) >= source.width || unsigned(y) >= source.height) return 0;
    return source.alpha[unsigned(y) * source.width + unsigned(x)];
}

void check(const Dense &source) {
    Glyph glyph;
    assert(convert(source, glyph) && glyph.high);
    assert(glyph.advance == (source.width ? int(source.width + 3) / 4 + 2 : 7));
    for (unsigned y = 0; y < 96; ++y) {
        for (unsigned x = 0; x < 96; ++x) {
            const auto nibble = ((*glyph.high)[y * 48 + x / 2] >> ((x & 1) * 4)) & 15u;
            assert(nibble == (sample(source, int(x), int(y)) * 15 + 127) / 255);
        }
    }
    for (unsigned y = 0; y < 24; ++y) {
        for (unsigned x = 0; x < 24; ++x) {
            unsigned sum = 0;
            for (int dy = 0; dy < 4; ++dy)
                for (int dx = 0; dx < 4; ++dx)
                    sum += sample(source, int(x * 4) + dx, int(y * 4) + dy);
            const auto nibble = (glyph.alpha4[y * 12 + x / 2] >> ((x & 1) * 4)) & 15u;
            assert(nibble == (sum * 15 + 2040) / 4080);
        }
    }
}
}

int main() {
    std::mt19937 rng(24520);
    for (unsigned i = 0; i < 180; ++i) {
        Dense source;
        source.x = int(rng() % 100) - 30;
        source.y = int(rng() % 73) - 76;
        source.width = 1 + rng() % 88;
        source.height = 1 + rng() % (20 - source.y);
        source.alpha.resize(source.width * source.height);
        for (auto &alpha : source.alpha) alpha = std::uint8_t(rng());
        source.alpha[0] = 255;
        check(source);
    }
    check(Dense{}); // space owns a transparent tile at both scales.

    Dense source{0, -20, 64, 8, 8, std::vector<std::uint8_t>(64, 255)};
    Glyph original;
    assert(convert(source, original));
    Dense other_bearing = source;
    other_bearing.x = -192;
    other_bearing.advance = 128;
    Glyph shifted;
    assert(convert(other_bearing, shifted));
    assert(shifted.advance == original.advance && shifted.alpha4 == original.alpha4 && *shifted.high == *original.high);

    std::vector<Dense> invalid(11, source);
    invalid[0].x = -193;
    invalid[1].y = -77;
    invalid[2].x = 193;
    invalid[3].y = 14;
    invalid[4].width = 193;
    invalid[5].alpha.pop_back();
    invalid[6].advance = 0;
    invalid[7].advance = 192 * 64 + 1;
    invalid[8].width = 89;
    invalid[8].alpha.assign(invalid[8].width * invalid[8].height, 255);
    invalid[9].height = 0;
    invalid[9].alpha.clear();
    invalid[10].alpha.assign(64, 0);
    for (const auto &bad : invalid) {
        auto output = original;
        assert(!convert(bad, output));
        assert(output.advance == original.advance && output.alpha4 == original.alpha4 && output.high == original.high);
    }
    std::cout << "180 paired PC tiles, transparent space and 11 atomic rejection cases passed\n";
}
