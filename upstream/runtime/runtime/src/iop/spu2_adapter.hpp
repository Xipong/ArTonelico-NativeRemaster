#pragma once
#include "at1_spu_mixer.hpp"
#include "iop/spu2_state.hpp"

namespace ps2::iop::spu2::adapter {

// CRI consumes stream banks and their DMA completion at the next half
// boundary. It has no reader of the physical SPU diagnostic rings.
inline constexpr bool mapped_rings = false;
constexpr unsigned lead_frames(unsigned pos) {
    constexpr unsigned half = kInputFrames / 2;
    return half - pos % half;
}
inline constexpr unsigned adma_delay = 0;
constexpr unsigned dma_delay(std::uint32_t) { return 0; }

inline void reset() { g_cinematic_reverb = {}; }

struct Checkpoint {
    static void memory(ps2::state::Stream &s, std::vector<std::uint16_t> &ram,
                       Core (&)[2], std::int32_t (&history)[2][2]) {
        s.bytes(ram.data(), kRamWords * sizeof(std::uint16_t));
        s.pod(history);
    }
    static void voices(ps2::state::Stream &s, Core &k, const std::vector<std::uint16_t> &) {
        for (auto &voice : k.voices) voice.state(s);
        s.fields(k.attr, k.admas, k.irqa, k.tsa, k.statx_settling);
    }
    static void finish(ps2::state::Stream &s) {
        auto &[saved, settings] = g_cinematic_reverb;
        s.fields(saved, settings.studio_large, settings.depth);
    }
};
} // namespace ps2::iop::spu2::adapter
