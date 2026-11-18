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
// A missing handoff selects legacy PS2_SCALE; the public frontend sends 100.
inline bool render_percent(const char *text, int &out) {
    if (!text) { out = 0; return true; }
    const std::string_view word(text);
    if      (word == "50")  out = 50;
    else if (word == "75")  out = 75;
    else if (word == "100") out = 100;
    else if (word == "125") out = 125;
    else if (word == "150") out = 150;
    else if (word == "200") out = 200;
    else return false;
    return true;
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
// Before the first GS packet, only the title's ordinary raster domain is known.
// Presentation uses the real DISPLAY rectangle once the guest supplies it.
constexpr std::uint32_t kAt1RasterWidth = 640, kAt1RasterHeight = 448;
struct RasterPlan {
    std::uint32_t width, height, requested_scale; // target coverage, before grid rounding/capping
    int scale;
};
// Actual PC scene texture dimensions; independent of guest buffers and sample grids.
struct SceneExtent { std::uint32_t width, height; };
constexpr SceneExtent scene_extent(int fitted_width, int fitted_height, int percent) {
    if (fitted_width <= 0 || fitted_height <= 0 || percent < 50 || percent > 200) return {};
    const auto target = [percent](int size) {
        return static_cast<std::uint32_t>((static_cast<std::uint64_t>(size) * percent + 99) / 100);
    };
    return {target(fitted_width), target(fitted_height)};
}
inline RasterPlan raster_plan(Rect view, std::uint32_t source_width, std::uint32_t source_height, int percent, int limit) {
    const auto [width, height] = scene_extent(view.width, view.height, percent);
    if (!width || !height || !source_width || !source_height) return {};
    const auto ceil_div = [](std::uint32_t n, std::uint32_t d) { return 1 + (n - 1) / d; };
    const auto sx = ceil_div(width, source_width), sy = ceil_div(height, source_height);
    const auto requested = sx > sy ? sx : sy;
    if (limit > kMaxScale) limit = kMaxScale;
    return {width, height, requested, limit <= 0 ? 0 : requested > static_cast<unsigned>(limit) ? limit : static_cast<int>(requested)};
}
// Internal flag in the existing blit uniform, not a host look setting.
inline std::uint32_t presentation_options(std::uint32_t look, bool output_driven) {
    return (look & 0x7fffffffu) | (output_driven ? 0x80000000u : 0u);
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
