#include "at1_native_music.hpp"
#include "at1_audio_codec.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cstring>
#include <ostream>
#include <stdexcept>

namespace ps2::at1_native_music {
// Composition order preserves one owner and all original hook call sites.
#include "at1_audio_guest_read.inc"
#include "at1_audio_trace.inc"

#include "at1_audio_replacement.inc"

#include "at1_audio_adx.inc"
}

#include "at1_audio_loop.inc"
