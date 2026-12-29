#pragma once

// Opt-in Windows QA. Only .cpp owners include this journal. It does not carry
// input or alter a receipt, phase, submission, timer, or GPU readback.
#ifdef _WIN32
#include "ps2/input_journal.hpp"
namespace at1_input_response {
using Number=unsigned long long;
// The window thread owns the current event through synchronous dispatch.
inline std::uint64_t event_tick{};

inline const auto &range() {
    static const auto window=ps2::diagnostics::SourceFrameRange<512>::from_environment("AT1_INPUT_RESPONSE_TRACE");
    return window;
}
inline bool enabled() { return bool(range()); }
inline bool includes(std::uint64_t frame) { return range().includes(frame); }
using ps2::os::qpc;

// x/z values are f32 bits; host input coordinates are packed integer values.
enum Tag { mouse, dispatch, goal, sweep, world };
inline constexpr const char *names[]{"sdl", "dispatch", "goal", "sweep", "world"};
using Journal = ps2::diagnostics::InputJournal<names>;
inline Journal &journal() { static Journal value; return value; }
inline void add(Tag tag, ps2::diagnostics::InputFields data) { journal().add(tag, data); }
}
#endif
