#pragma once

#include <cstdint>

namespace ps2::state {
class Stream;
}

namespace ps2::gs::at1_new_game_transition {
struct ReadbackSlice;
}

namespace ps2::vif {

void state(ps2::state::Stream &s);

void reset();
void reset_ingress();
// VIF0 latches this ITOP when it starts a VU0 program.
std::uint32_t itop(int unit);
void stats();
void transfer(int unit, const std::uint8_t *data, std::uint32_t qwc);
void transfer_words(int unit, const std::uint32_t *words, std::uint32_t count);
void transfer_capture_setup(const std::uint8_t *data, const gs::at1_new_game_transition::ReadbackSlice &slice);
void transfer_queued(std::uint32_t count, const std::uint8_t *data, std::uint32_t bytes);
void transfer_queued_capture(const std::uint8_t *data, std::uint32_t bytes);
bool stalled(int unit);
std::uint32_t read(int unit, std::uint32_t reg);
void write(int unit, std::uint32_t reg, std::uint32_t value);

}
