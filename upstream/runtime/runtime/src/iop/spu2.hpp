#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

namespace ps2::state {
class Stream;
}

namespace ps2::iop::spu2 {

void state(ps2::state::Stream &s);

void reset();
// The IOP queue that held the next sound tick was emptied (an IOP reset): the next register access schedules a new one.
void restart_ticks();
std::uint16_t *ram();
std::uint32_t read(std::uint32_t a, unsigned size);
void write(std::uint32_t a, std::uint32_t v, unsigned size);
void dma(int core, std::uint32_t madr, std::uint32_t words, bool to_spu, int channel);
void dma_stop(int core);
void dump_audio(const char *path);
void dump_voices();
void set_sink(std::function<void(const std::int16_t *samples, std::size_t frames)> sink);
using NativeStreamInput = bool (*)(std::int32_t (*stereo)[2], std::size_t frames);
void set_native_stream_input(NativeStreamInput);
struct SequenceBus {
    std::int32_t (*dry[2])[2];
    std::int32_t (*wet[2])[2];
};
using NativeSequenceInput = void (*)(std::uint64_t iop_cycles, SequenceBus, std::size_t frames);
void set_native_sequence_input(NativeSequenceInput);
bool sequence_studio_reverb(unsigned core);
void set_sequence_studio_reverb(unsigned core);
void set_sequence_reverb_depth(unsigned core, std::uint16_t amount);
bool voice_transfer_active(unsigned core);
void configure_game_mixer(bool clear_work);
void clear_game_reverb_work();
void begin_cinematic_audio();
void end_cinematic_audio(bool clear_work);
// Both callbacks belong to the serialized producer/EE owner. A discontinuity
// revokes queued host output before reset/load starts, including failed loads.
// The host callback must only request a callback-thread flush; it must not wait
// for an audio device or change the SPU's restored simulation state.
void set_output_discontinuity_sink(std::function<void()> sink);
void output_discontinuity();

}
