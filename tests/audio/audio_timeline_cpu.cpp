// Production SPU/reset/state owner -> actual host queue. No device or game data.
#include "iop/spu2.hpp"
#include "iop/iop.hpp"
#include "iop/kernel.hpp"
#include "ps2/system.hpp"
#include "at1_hip_scene.hpp"
#include "stretch.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <vector>

namespace fixture {
std::uint64_t clock{}, next{};
ps2::iop::kernel::JobHandler handler{};
std::unique_ptr<ps2sound::SoundPipe> pipe;
int sample{};
void advance() {
    clock = next;
    handler(ps2::iop::kernel::Job{ps2::iop::kernel::kJobSpuTick});
}
}
namespace ps2::iop {
std::uint8_t g_ram[kRamSize + 16]{};
void bad_span(const char *, std::uint32_t, std::uint64_t, const char *) {}
}
namespace ps2::iop::hw {
void dma_progress(unsigned, std::uint32_t) {}
void raise_interrupt(unsigned) {}
}
namespace ps2::iop::kernel {
std::uint64_t now() { return fixture::clock; }
void register_job(std::uint32_t kind, JobHandler callback) {
    if (kind == kJobSpuTick) fixture::handler = callback;
}
void schedule(std::uint64_t at, const Job &job) {
    if (job.kind == kJobSpuTick) fixture::next = at;
}
}
namespace ps2::iop {
void state(ps2::state::Stream &stream) { spu2::state(stream); }
}

namespace {
namespace spu = ps2::iop::spu2;
void feed(int left = 13000) {
    fixture::sample = left;
    fixture::advance();
}
void render(bool silent, bool adaptive, bool reversed = false) {
    std::array<std::int16_t, 64> output{};
    fixture::pipe->render(output.data(), output.size() / 2, 0.0);
    const bool all_zero = std::all_of(output.begin(), output.end(), [](auto v) { return v == 0; });
    assert(all_zero == silent);
    if (reversed) for (unsigned i = 0; i < output.size(); i += 2) {
        assert(output[i] <= 0 && output[i + 1] >= 0);
    }
    if (!silent && !adaptive && !reversed) for (unsigned i = 0; i < output.size(); i += 2) {
        assert(output[i] == 12998 && output[i + 1] == -13000);
    }
}
void scenario(bool adaptive, const char *path) {
    ps2sound::PipeConfig config; config.stretch = adaptive; config.restart_ms = 0;
    fixture::pipe = std::make_unique<ps2sound::SoundPipe>(config);
    ps2::set_audio_discontinuity_sink([] {
        fixture::pipe->flush();
    });
    spu::set_sink([](const std::int16_t *data, std::size_t frames) {
        fixture::pipe->push(data, frames, 0.0);
    });
    spu::set_native_stream_input([](std::int32_t (*samples)[2], std::size_t count) {
        for (std::size_t i = 0; i < count; ++i) {
            samples[i][0] = fixture::sample;
            samples[i][1] = -fixture::sample;
        }
        return true;
    });
    spu::reset();
    render(true, adaptive);
    feed(); render(false, adaptive);

    feed();
    assert(ps2::save_state(path));
    render(false, adaptive);  // saving preserves playback
    std::ifstream input(path, std::ios::binary);
    const std::vector<std::uint8_t> saved{std::istreambuf_iterator<char>(input), {}};

    feed();
    assert(ps2::load_state(saved.data(), saved.size()));
    render(true, adaptive);
    feed(); render(false, adaptive);

    feed();
    const std::uint8_t invalid[] = {0, 1, 2};
    assert(!ps2::load_state(invalid, sizeof invalid));
    render(false, adaptive);  // early refusal leaves queued sound alone

    feed();
    auto partial = saved;
    partial.erase(partial.end() - 11, partial.end() - 9);
    assert(!ps2::load_state(partial.data(), partial.size()));
    render(true, adaptive);  // late refusal drops partially restored audio
    feed(); spu::reset(); render(true, adaptive);
    feed(); render(false, adaptive);

    feed();
    assert(ps2::load_state(saved.data(), saved.size()));
    feed(-13000);
    render(false, adaptive, true);  // first replacement block has the new polarity

    feed();
    ps2::set_audio_discontinuity_sink({});
    spu::reset();
    render(false, adaptive);  // detaching the host leaves its existing PCM alone
    spu::set_native_stream_input(nullptr);
    spu::set_sink({}); fixture::pipe.reset();
}
}
int main(int argc, char **argv) {
    assert(argc == 2);
    ps2::hip_scene::reset_source(true);
    scenario(false, argv[1]);
    scenario(true, argv[1]);
    std::cout << "audio timeline: real PCM, save/refused load preserve, admitted load/reset discard, direct/adaptive PASS\n";
}
