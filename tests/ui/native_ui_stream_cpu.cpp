// Native pixel-stream transport checked against an independent sampling/blend
// oracle. No shader or framebuffer bridge is substituted for a game acceptance.
#include "at1_native_ui.hpp"
#include "../native_ui_samples.hpp"
#include <iostream>
#include <stdexcept>

using namespace at1::native_ui;
namespace {
unsigned checks = 0;
void check(bool value) {
    ++checks;
    if (!value) throw std::runtime_error("native pixel stream " + std::to_string(checks));
}
Canvas expand(const Canvas &source, const PixelStream &stream) {
    Canvas decoded = source;
    std::fill(decoded.rgba.begin(), decoded.rgba.end(), 0);
    const auto d = source.raster_scale, words = 1 + d * d;
    check(stream.words.size() == stream.count * words);
    for (unsigned n = 0; n < stream.count; ++n) {
        const auto pixel = stream.words[n * words];
        check(pixel < source.width * source.height);
        check(n == 0 || pixel > stream.words[(n - 1) * words]);
        for (unsigned y = 0; y < d; ++y) for (unsigned x = 0; x < d; ++x)
            decoded.rgba[((pixel / source.width) * d + y) * source.width * d +
                         (pixel % source.width) * d + x] = stream.words[n * words + 1 + y * d + x];
    }
    return decoded;
}
}
int main() {
  try {
    for (unsigned d : {1u, 2u, 4u}) for (unsigned pattern = 0; pattern < 7; ++pattern) {
        Canvas c{11, 9, 16, 12, std::vector<std::uint32_t>(16 * 12 * d * d), d};
        for (unsigned y = 0; y < c.height * d; ++y) for (unsigned x = 0; x < c.width * d; ++x) {
            unsigned alpha = ((x / d + 7 * (y / d) + pattern) % 11 == 0)
                ? (x * 43 + y * 71 + pattern) % 129 : 0;
            if (pattern == 1) alpha = 0; // nonzero hidden RGB on the entire page
            if (pattern == 2 && (x % d != d - 1 || y % d != d - 1)) alpha = 0;
            const auto rgb = ((x * 83 + y * 29) & 255) | (((x * 19 + y * 101) & 255) << 8) |
                             (((x * 67 + y * 47) & 255) << 16);
            c.rgba[y * c.width * d + x] = rgb | (alpha << 24);
        }
        PixelStream stream{{0xdeadbeef}, 42};
        check(make_pixel_stream(c, stream));
        check(stream.words.size() < c.rgba.size());
        const auto decoded = expand(c, stream);
        for (unsigned scale = 1; scale <= 6; ++scale)
        for (unsigned pixel = 0; pixel < c.width * c.height; ++pixel)
        for (unsigned k = 0; k < scale * scale; ++k) {
            const auto a = native_ui_samples::sample(c, pixel, k, scale);
            const auto b = native_ui_samples::sample(decoded, pixel, k, scale);
            const auto destination = 0xb749a125u ^ (pixel * 0x137d391u + k * 0x1191a79u);
            check(blend(a, destination) == blend(b, destination));
        }
    }
    PixelStream untouched{{11, 22, 33}, 7};
    const auto original = untouched.words;
    Canvas c{0, 0, 3, 1, {0, 0x80443322, 0}};
    check(make_pixel_stream(c, untouched));
    check(untouched.count == 1 && untouched.words == std::vector<std::uint32_t>({1, 0x80443322}));
    for (unsigned reason = 0; reason < 7; ++reason) {
        auto bad = c;
        untouched = {original, 7};
        if (reason == 0) bad.raster_scale = 3;
        if (reason == 1) bad.rgba.pop_back();
        if (reason == 2) bad.rgba.back() = 0x81ffffff;
        if (reason == 3) bad.width = 0xffffffffu;
        if (reason == 4) bad.x = -1;
        if (reason == 5) bad.rgba.assign(3, 0x80ffffff); // dense is smaller
        if (reason == 6) { bad.width = 2; bad.rgba.pop_back(); } // equal size is not a win
        check(!make_pixel_stream(bad, untouched));
        check(untouched.count == 7 && untouched.words == original);
    }
    c = {0, 0, 640, 448, std::vector<std::uint32_t>(640 * 448 * 16, 0x00abcdef), 4};
    c.rgba.back() = 0x80aabbcc;
    check(make_pixel_stream(c, untouched));
    check(untouched.count == 1 && untouched.words.size() == 17);
    check(untouched.words.front() == 640 * 448 - 1 && untouched.words.back() == 0x80aabbcc);
    c.rgba.back() = 0x00aabbcc;
    check(make_pixel_stream(c, untouched));
    check(untouched.count == 0 && untouched.words.empty());
    std::cout << "{\"checks\":" << checks << ",\"gpu_executed\":false}\n";
  } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
