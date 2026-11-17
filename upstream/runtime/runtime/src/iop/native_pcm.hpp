#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define AT1_NATIVE_PCM_SSE2 1
#endif

namespace ps2::audio::native_pcm {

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
