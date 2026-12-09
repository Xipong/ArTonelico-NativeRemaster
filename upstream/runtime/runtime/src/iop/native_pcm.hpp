#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define AT1_NATIVE_PCM_SSE2 1
#endif

namespace ps2::audio::native_pcm {

// Round a left-aligned signed sample to nearest even and cap positive overflow.
inline std::int16_t round_to_s16(std::int32_t fullscale) {
    const auto high = fullscale >> 16;
    const auto low = static_cast<std::uint16_t>(fullscale);
    const int increment = (low + 0x7fff + (high & 1)) >> 16;
    return static_cast<std::int16_t>(std::min(high + increment, 32767));
}

// Decoder-independent stereo summing boundary used by the production mixer.
// Gains are signed Q15 (-32768..32768); negative gain preserves phase inversion.
// Never clamp a source before summing: loud sources can cancel each other.
// A wide accumulator retains headroom for every voice/core; conversion to the
// current PCM16 device contract happens once, after all contributions are added.
class StereoMixer {
public:
    struct Sample {
        std::int64_t left{}, right{};
        std::array<std::int16_t, 2> pcm16() const {
            return {saturate(left), saturate(right)};
        }
    private:
        static std::int16_t saturate(std::int64_t value) {
            return static_cast<std::int16_t>(std::clamp<std::int64_t>(value, -32768, 32767));
        }
    };
    // This mixer is stack-local to one output frame and has no cursor, clock,
    // allocation, decoder or global source ownership.
    Sample add(std::int32_t left, std::int32_t right,
               std::int32_t gain_left = 32768, std::int32_t gain_right = 32768) {
        const Sample source{(std::int64_t(left) * gain_left) >> 15,
                            (std::int64_t(right) * gain_right) >> 15};
        total_.left += source.left;
        total_.right += source.right;
        return source; // caller may retain its separate pre-master diagnostic ring
    }
    std::array<std::int16_t, 2> pcm16() const { return total_.pcm16(); }
private:
    Sample total_{};
};

// Complete, separately owned planar PCM spans -> interleaved host PCM. No
// guest addresses, alignment requirement, allocation or audio-clock mutation.
// Preserve sample bits; gain/saturation belongs to the downstream mixer.
inline void interleave(const std::uint8_t *left, const std::uint8_t *right,
                       std::size_t frames, std::int16_t (*out)[2]) {
    std::size_t n = 0;
#if defined(AT1_NATIVE_PCM_SSE2)
    for (; n + 8 <= frames; n += 8) {
        const auto l = _mm_loadu_si128(reinterpret_cast<const __m128i *>(left + n * 2));
        const auto r = _mm_loadu_si128(reinterpret_cast<const __m128i *>(right + n * 2));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(out + n), _mm_unpacklo_epi16(l, r));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(out + n + 4), _mm_unpackhi_epi16(l, r));
    }
#endif
    for (; n < frames; ++n) {
        std::memcpy(&out[n][0], left + n * 2, 2);
        std::memcpy(&out[n][1], right + n * 2, 2);
    }
}

}
