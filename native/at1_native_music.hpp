#pragma once
#include <array>
#include <cstdint>
#include <iosfwd>
#include <span>
#include <string_view>
#include "ps2/cpu.hpp"
#include "at1_audio_contract.hpp"
#include "at1_audio_trace.hpp"

namespace ps2::at1_native_music {
// Exact retail decoder pair; false means untouched generated fallback.
bool decode_adx_pair(Cpu &);
// Independent left/right sample pair; does not change transport ownership.
bool decode_adx_stereo_pair(Cpu &);
// Full mono block only when no original backedge can preempt.
bool decode_adx_mono_block(Cpu &);
// Complete two-channel block under the same original scheduler contract.
bool decode_adx_stereo_block(Cpu &);
}
