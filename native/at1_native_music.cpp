#include "at1_native_music.hpp"
#include "at1_audio_codec.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cstring>
#include <ostream>

namespace ps2::at1_native_music {
#include "at1_audio_guest_read.inc"
#include "at1_audio_trace.inc"
#include "at1_audio_adx.inc"
}
