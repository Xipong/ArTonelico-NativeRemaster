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
// The EE scheduler can enter each decoder at its sample or interior dispatch entry.
void decode_adx_pair(Cpu &);
void finish_adx_pair(Cpu &);
void decode_adx_stereo_pair(Cpu &);
void decode_adx_stereo_payload(Cpu &);
}
