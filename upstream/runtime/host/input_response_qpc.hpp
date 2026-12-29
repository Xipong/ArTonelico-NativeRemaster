#pragma once

// Opt-in Windows QA. Only .cpp owners include this journal. It does not carry
// input or alter a receipt, phase, submission, timer, or GPU readback.
#ifdef _WIN32
#include "ps2/input_journal.hpp"
namespace at1_input_response {
using namespace ps2::diagnostics::input_response;
// The window thread owns the current event through synchronous dispatch.
inline std::uint64_t event_tick{};

// x/z values are f32 bits; host input coordinates are packed integer values.
enum Tag { mouse, dispatch, goal, sweep, world };
inline constexpr const char *names[]{"sdl", "dispatch", "goal", "sweep", "world"};
inline auto &journal() { return ps2::diagnostics::InputJournal<names>::instance(); }
inline void add(Tag tag, ps2::diagnostics::InputFields data) { journal().add(tag, data); }
}
#endif
