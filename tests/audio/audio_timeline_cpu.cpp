// Production SPU/reset/state owner -> actual host queue. No device or game data.
#include "iop/spu2.cpp"
#include "at1_native_effect_assets.hpp"
#include "stretch.hpp"
#include <atomic>
#include <cassert>
#include <iostream>
#include <memory>

namespace fixture {
std::uint64_t clock{}, next{};
ps2::iop::kernel::JobHandler handler{};
std::unique_ptr<ps2sound::SoundPipe> pipe;
unsigned discontinuities{}, archive_resets{};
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
namespace ps2::at1_native_effect_assets {
// The extracted load_state() also revokes renderer-only asset leases.
Session &session() noexcept { static Session instance; return instance; }
void Session::reset() noexcept {}
}
namespace at1::field_grid {
struct Collision { void reset() {} };
Collision &collision_owner() { static Collision collision; return collision; }
}
// The audio fixture has no renderer or resident geometry to retire.
namespace ps2::at1_archive_io { void reset() {} }
namespace ps2::at1_movie_file { void reset() {} }
namespace ps2::at1_game_cadence { void reset() {} }
namespace ps2::at1_field_rooms { struct Rooms { void clear() {} } rooms; }
namespace ps2::at1_scene_lists::stage_environment { void reset_source() {} }
namespace ps2::at1_room_objects_source { void retire_timeline() {} }
namespace ps2::at1_battle_targets { struct Encounter { void clear() {} } encounter; }
namespace ps2::at1_battle_initiative { struct Encounter { void clear() {} } encounter; }
namespace ps2::at1_card_service { void reset() {} }
namespace ps2::at1_sequence_source { void reset() {} }
namespace ps2::scene_source { std::atomic<std::uint64_t> world_epoch{}; }
namespace ps2::hip_scene { void reset_source(bool) {} }
namespace ps2::hip_textures { void reset() {} }
namespace ps2::at1_effect_graph_cut { void cancel() {} }
namespace ps2::at1_actor_projection { void reset() {} }
namespace ps2::at1_hse_timeline { void reset() {} }
namespace ps2::at1_model_collection { void reset() {} }
namespace ps2::at1_event_vm { void reset() {} }
namespace ps2::at1_scene_registry { struct Actors { void clear() {} } actors; }
namespace ps2::at1_display_source { struct Owner { void reset() {} } owner; }
namespace ps2::source_memory_revision { void replace_ram(const void *) {} }
namespace ps2::at1_mono_audio {
void reset() { ++fixture::archive_resets; }
}
namespace ps2::at1_geometry {
struct EmptyWorldResources { void clear() {} } world_resources;
std::atomic<void (*)(std::uint32_t, std::uint32_t)> world_retire{};
}
namespace ps2 {
void reset_native_input() {} // input lifecycle is exercised by its own public-runtime fixtures
std::uint8_t g_ram[1]{};
// State serialization here owns only the SPU. Full machine header/package
// admission is exercised by native_state_layout_fixture.cpp; this controlled
// gate models admission before any audio timeline is retired.
void preflight_state_load(const std::uint8_t *data, std::size_t size) {
    state::Reader prefix(data, size);
    prefix.tag("machine");
}
bool g_resumed{};
std::uint64_t g_frames{};
void machine_state(state::Stream &stream) {
    stream.tag("machine"); // can fail before the SPU owner is reached
    iop::spu2::state(stream);
}
// INSERT_PRODUCTION_LOAD_STATE
// INSERT_PRODUCTION_SINK_SETTER
}

namespace {
namespace spu = ps2::iop::spu2;
void feed(int left = 13000) {
    // Fill the actual ADMA input consumer, not the final sink directly.
    auto &core = spu::g_cores[0];
    core.input_count = spu::kBatch;
    core.input_read = 0;
    for (auto &frame : core.input) { frame[0] = left; frame[1] = -left; }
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
void scenario(bool adaptive) {
    ps2sound::PipeConfig config; config.stretch = adaptive; config.restart_ms = 0;
    fixture::pipe = std::make_unique<ps2sound::SoundPipe>(config);
    ps2::set_audio_discontinuity_sink([] {
        ++fixture::discontinuities;
        fixture::pipe->flush();
    });
    spu::set_sink([](const std::int16_t *data, std::size_t frames) {
        fixture::pipe->push(data, frames, 0.0);
    });
    spu::reset(); render(true, adaptive); // clear initial owner epoch
    feed(); render(false, adaptive);

    // Saving preserves current playback and does not produce a discontinuity.
    feed();
    const auto before_save = fixture::discontinuities;
    ps2::state::Writer saved; ps2::machine_state(saved);
    assert(before_save == fixture::discontinuities);
    render(false, adaptive);

    feed(); const auto before_load = fixture::discontinuities;
    const auto archive_before_load = fixture::archive_resets;
    assert(ps2::load_state(saved.out.data(), saved.out.size()));
    assert(fixture::discontinuities >= before_load + 1);
    assert(fixture::archive_resets == archive_before_load + 1);
    render(true, adaptive); // neither old queued frames nor adaptive tail survives
    feed(); render(false, adaptive);

    // A refused snapshot does not replace the current timeline or its audio.
    feed(); const auto before_bad = fixture::discontinuities;
    const auto queued_before_bad = fixture::pipe->queued_ms();
    const std::uint8_t invalid[] = {0, 1, 2};
    assert(!ps2::load_state(invalid, sizeof invalid));
    assert(fixture::discontinuities == before_bad);
    assert(fixture::archive_resets == archive_before_load + 1);
    assert(fixture::pipe->queued_ms() == queued_before_bad);
    render(false, adaptive);

    // A late truncated load also revokes output before mutating any restored core.
    feed();
    assert(!ps2::load_state(saved.out.data(), saved.out.size() - 1));
    assert(fixture::archive_resets == archive_before_load + 2);
    render(true, adaptive);
    // Cold reset/warm IOP reset uses the same notification without a quick key.
    feed(); const auto before_reset = fixture::discontinuities;
    spu::reset(); assert(fixture::discontinuities == before_reset + 1);
    render(true, adaptive);
    feed(); render(false, adaptive);

    // The producer can already have published the replacement timeline before
    // the first callback after a load. The old queue and fade must disappear,
    // while that first new batch plays with its own stereo polarity.
    feed();
    assert(ps2::load_state(saved.out.data(), saved.out.size()));
    assert(fixture::pipe->queued_ms() == 0);
    feed(-13000);
    assert(fixture::pipe->queued_ms() == double(spu::kBatch) * 1000 / ps2sound::kRate);
    render(false, adaptive, true);

    ps2::set_audio_discontinuity_sink({});
    const auto detached = fixture::discontinuities;
    spu::reset(); assert(fixture::discontinuities == detached);
    spu::set_sink({}); fixture::pipe.reset();
}
}
int main() {
    scenario(false); scenario(true);
    std::cout << "audio timeline: real PCM, save/refused load preserve, admitted load/reset discard, direct/adaptive PASS\n";
}
