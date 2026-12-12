#include "at1_caption_outline.hpp"

#include <cassert>
#include <random>

namespace {
using at1::caption_outline::Mask;

void check(const Mask &ink, int width, int height) {
    for (int radius = 0; radius <= 10; ++radius) {
        const auto rim = at1::caption_outline::dilate(ink, width, height, radius);
        assert(rim.size() == ink.size());
        // Independent definition over all pairs of pixels, including the
        // exact circumference. No padding or thresholding of partial coverage.
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                std::uint8_t expected = 0;
                for (int j = 0; j < height; ++j) {
                    for (int i = 0; i < width; ++i) {
                        const int dx = i - x, dy = j - y;
                        if (dx * dx + dy * dy <= radius * radius)
                            expected = std::max(expected, ink[j * width + i]);
                    }
                }
                assert(rim[y * width + x] == expected);
            }
        }
    }
}
}

int main() {
    Mask ink(23 * 23);
    ink[11 * 23 + 11] = 127;
    ink.front() = 255;
    ink.back() = 1;
    check(ink, 23, 23);

    std::mt19937 random(987);
    for (int width : {1, 3, 32, 37}) {
        for (int height : {1, 5, 23}) {
            Mask coverage(width * height);
            for (auto &value : coverage) value = std::uint8_t(random());
            check(coverage, width, height);
        }
    }
}
