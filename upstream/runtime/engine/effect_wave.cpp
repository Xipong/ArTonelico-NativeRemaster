#include "at1/effect_wave.hpp"

#include <cmath>
#include <numbers>

namespace at1::effect_wave {

bool compose(const Surface &surface, const Wave &wave, std::span<Strip> strips) noexcept {
    constexpr unsigned max_extent = 4096;
    constexpr float max_coordinate = 131072.0f;
    const auto bounded = [](float v) { return std::isfinite(v) && std::abs(v) <= max_coordinate; };
    if (!surface.texture_width || !surface.texture_height || !surface.bands ||
        surface.texture_width > max_extent || surface.texture_height > max_extent ||
        surface.bands > max_extent || surface.bands != strips.size() ||
        !bounded(surface.x) || !bounded(surface.y) ||
        !bounded(surface.width) || !bounded(surface.height) || surface.width <= 0 || surface.height <= 0 ||
        !bounded(wave.amplitude) || !std::isfinite(wave.phase) ||
        !std::isfinite(wave.half_period) || wave.half_period < 1.0 ||
        (wave.axis != Axis::vertical_bands && wave.axis != Axis::horizontal_bands)) return false;

    const bool across = wave.axis == Axis::horizontal_bands;
    const auto texels = across ? surface.texture_height : surface.texture_width;
    const double length = across ? surface.height : surface.width;
    const double across_start = across ? surface.y : surface.x;
    const double along_start = across ? surface.x : surface.y;
    const double along_length = across ? surface.width : surface.height;
    const double band = length / surface.bands;
    const double radians_per_band = std::numbers::pi / wave.half_period;
    const double start = std::remainder(wave.phase, 2.0 * std::numbers::pi);
    const auto center_band = surface.bands / 2;
    for (unsigned i = 0; i < surface.bands; ++i) {
        const auto index = (i * texels) / surface.bands;
        const float ulo = float(index) / float(texels);
        const float uhi = float(index+1) / float(texels);
        const double phase = start + (double(i) - center_band) * radians_per_band;
        const double a = along_start + double(wave.amplitude) * std::sin(phase);
        const double b = across_start + i * band;
        const float a0 = float(a), a1 = float(a + along_length);
        const float b0 = float(b), b1 = float(across_start + (i + 1) * band);
        strips[i] = across ? Strip{a0,b0,a1,b1,0,ulo,1,uhi} : Strip{b0,a0,b1,a1,ulo,0,uhi,1};
    }
    return true;
}

} // namespace at1::effect_wave
