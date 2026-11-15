#pragma once
// Project-owned, dependency-free contract; copied into runtime/include/ps2/native_video.hpp by the patch.
#include <cstdint>
#include <string_view>

namespace ps2::native_video {
constexpr int kMaxScale = 6;
constexpr int kMaxClientDimension = 2147483647; // SDL's signed int input, NOT a device capability promise.

inline bool decimal(std::string_view text, int maximum, int &out) {
    if (text.empty()) return false;
    int value = 0;
    for (char ch : text) {
        if (ch < '0' || ch > '9' || value > (maximum - (ch - '0')) / 10) return false;
        value = value * 10 + ch - '0';
    }
    if (value < 1 || value > maximum) return false;
    out = value;
    return true;
}
inline bool scale(const char *text, int &out) {
    if (!text) { out = 1; return true; }
    return decimal(text, kMaxScale, out);
}
inline int cycle_scale(int current, int step) {
    const auto n = static_cast<std::int64_t>(current) - 1 + step;
    return static_cast<int>((n % kMaxScale + kMaxScale) % kMaxScale) + 1;
}
struct Initial {
    int width = 960, height = 720;
    bool fullscreen = false;
};
inline const char *initial(const char *width, const char *height, const char *fullscreen,
                           bool widescreen, bool cli_fullscreen, Initial &out) {
    out = {widescreen ? 1280 : 960, 720, cli_fullscreen};
    if ((width != nullptr) != (height != nullptr)) return "PS2_WINDOW_WIDTH and PS2_WINDOW_HEIGHT must be set together";
    if (width && (!decimal(width, kMaxClientDimension, out.width) || !decimal(height, kMaxClientDimension, out.height)))
        return "PS2_WINDOW_WIDTH/HEIGHT must be decimal integers in 1..2147483647";
    if (fullscreen) {
        const std::string_view word(fullscreen);
        if (word != "0" && word != "1") return "PS2_FULLSCREEN must be 0 or 1";
        out.fullscreen = cli_fullscreen || word == "1";
    }
    return nullptr;
}
struct Rect { int x, y, width, height; };
// Integer pixel fit, centered, no crop. At most one pixel of rounding asymmetry.
inline Rect fit(int width, int height, bool widescreen) {
    if (width <= 0 || height <= 0) return {0, 0, 0, 0};
    const std::int64_t n = widescreen ? 16 : 4, d = widescreen ? 9 : 3;
    int w = width, h = height;
    if (static_cast<std::int64_t>(width) * d > static_cast<std::int64_t>(height) * n)
        w = static_cast<int>(static_cast<std::int64_t>(height) * n / d);
    else
        h = static_cast<int>(static_cast<std::int64_t>(width) * d / n);
    // Sub-pixel-aspect windows still get one pixel, not an invalid zero viewport.
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    return {(width - w) / 2, (height - h) / 2, w, h};
}
struct Resources {
    std::uint64_t vram, scratch, readback;
};
inline Resources resources(int s) {
    if (s < 1 || s > kMaxScale) return {};
    const auto square = static_cast<std::uint64_t>(s) * s;
    // gpu.cpp: 4 MiB GS VRAM, 1 Mi words snapshot + TWO 512 Ki words display fields.
    return {(4ull << 20) * square, (8ull << 20) * square, (4ull << 20) * square};
}
inline bool supports_scale(int s, std::uint64_t storage_binding, std::uint64_t max_buffer) {
    if (s < 1 || s > kMaxScale) return false;
    const auto r = resources(s);
    return r.vram <= storage_binding && r.scratch <= storage_binding &&
           r.vram <= max_buffer && r.scratch <= max_buffer && r.readback <= max_buffer;
}
inline int supported_scale(std::uint64_t storage_binding, std::uint64_t max_buffer) {
    for (int s = kMaxScale; s >= 1; --s)
        if (supports_scale(s, storage_binding, max_buffer)) return s;
    return 0;
}
} // namespace ps2::native_video
