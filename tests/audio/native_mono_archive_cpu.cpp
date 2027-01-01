#include "at1_mono_audio.hpp"
#include "at1_game_data_layout.hpp"
#include "at1_audio_contract.hpp"
#include "ps2/native_adx.hpp"
#include "ps2/disc.hpp"
#include "ps2/generated.hpp"
#include "ps2/native_lossless_game.hpp"
#include "ps2/state.hpp"
#include "iop/spu2.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <semaphore>
#include <stdexcept>
#include <thread>

namespace {
using namespace ps2;
namespace mono = at1_mono_audio;
constexpr std::uint32_t done = 0x00149620;
constexpr std::size_t batch = 48;
using Output = std::array<std::int32_t, batch>;
std::filesystem::path audio_root;
ps2::at1::data::Layout installed;
std::atomic<unsigned> payload_reads{}, fail_through_read{};
std::atomic<bool> truncate_payload{};
std::atomic<std::uint64_t> truncate_mount{};
std::atomic<bool> hold_payload{};
std::atomic<std::uint64_t> held_offset{};
std::uint64_t mount{1};
iop::spu2::NativeStreamInput provider{};
std::atomic<unsigned> music_reads{};
std::vector<std::uint8_t> fixture_music;
std::vector<std::uint8_t> fixture_replacement_music;
bool gate_music_refill{};
std::binary_semaphore second_page(0), release_page(0), loop_read(0);
bool gate_replaced_music{};
std::atomic<unsigned> replaced_music_reads{};
std::binary_semaphore replaced_read(0), release_replaced_read(0);
enum class RestoreDelay { none, second_page, both_cues };
std::atomic<RestoreDelay> restore_delay{RestoreDelay::none};
std::counting_semaphore<2> restore_read(0), restore_release(0);
std::atomic<bool> gate_voice_restore{}, fail_first_restore{};
std::counting_semaphore<2> voice_restore_entered(0);
std::binary_semaphore voice_restore_release[2]{std::binary_semaphore(0),std::binary_semaphore(0)};
struct FirstBlockGate {
    std::string_view mode;
    std::binary_semaphore blocked{0}, resume{0}, prepared{0}, pending{0}, finish{0};
    std::atomic<unsigned> reads{};
} first_block;
struct StartupMusicGate {
    bool enabled{}, refill{};
    std::atomic<unsigned> event_reads{}, field_headers{};
    std::binary_semaphore entered{0}, resume{0}, field_entered{0};
} startup_music;
struct CancelledMusicGate {
    bool enabled{};
    std::atomic<unsigned> headers{}, payloads{}, replacement_reads{};
    std::binary_semaphore header_started{0}, release_header{0}, replacement_started{0};
} cancelled_music;

void check(bool good, const char *why) {
    if (!good) throw std::runtime_error(why);
}

Cpu request(unsigned a0, unsigned a1, unsigned a2 = 0) {
    Cpu cpu{};
    set32(cpu.r[4], a0);
    set32(cpu.r[5], a1);
    set32(cpu.r[6], a2);
    set32(cpu.r[31], done);
    return cpu;
}

void start(unsigned bank, unsigned member) {
    auto cpu = request(bank, member);
    check(mono::start(cpu) && cpu.pc == done, "mono control escaped to the guest transport");
}

void control(unsigned mode, unsigned bank, unsigned member) {
    auto cpu = request(mode, bank, member);
    check(mono::control(cpu) && cpu.pc == done, "mono control escaped to the guest transport");
}

void volume(unsigned group, unsigned member, int attenuation, bool handled = true) {
    auto cpu = request(group, member, static_cast<unsigned>(attenuation));
    check(mono::volume(cpu) == handled && (cpu.pc == done) == handled,
          "volume escaped its archive group");
}

bool emit_mono(std::int32_t *out, std::size_t frames) {
    std::int32_t stereo[batch][2]{};
    const bool ready = provider && provider(stereo, frames);
    for (std::size_t i = 0; i < frames; ++i) {
        check(stereo[i][0] == stereo[i][1], "mono cue leaked asymmetric stereo gain");
        out[i] += stereo[i][0];
    }
    return ready;
}

Output next() {
    Output answer{};
    check(emit_mono(answer.data(), answer.size()), "no active PCM output");
    return answer;
}

bool silent() {
    Output answer{};
    return !emit_mono(answer.data(), answer.size()) && answer==Output{};
}

void wait_for_reads(unsigned count) {
    for (unsigned attempt = 0; attempt < 3000 && payload_reads.load() < count; ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    check(payload_reads.load() >= count, "reader failed to select the indexed archive member");
}

Output wait_for_audio() {
    for (unsigned attempt = 0; attempt < 3000; ++attempt) {
        Output answer{};
        if (emit_mono(answer.data(), answer.size())) return answer;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    throw std::runtime_error("decoded retail member never became audible");
}

std::uint32_t le32(const std::uint8_t *p) {
    return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 |
           std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
}

std::vector<std::uint8_t> member(const std::filesystem::path &path, unsigned index) {
    std::ifstream input(path, std::ios::binary);
    std::array<std::uint8_t, 8> entry{};
    input.seekg(8 + index * 8);
    input.read(reinterpret_cast<char *>(entry.data()), entry.size());
    std::vector<std::uint8_t> result(le32(entry.data() + 4));
    input.seekg(le32(entry.data()));
    input.read(reinterpret_cast<char *>(result.data()), result.size());
    check(bool(input), "fixture lacks installed audio member");
    return result;
}

struct MusicReference {
    std::vector<std::int16_t> pcm;
    std::uint32_t loop_start{}, loop_end{};

    explicit MusicReference(unsigned cue, unsigned limit = UINT32_MAX) {
        auto encoded = cue == 77 && !fixture_replacement_music.empty() ? fixture_replacement_music : fixture_music;
        if (encoded.empty()) {
            const auto source = installed.open_stream_member(cue);
            check(source.read != nullptr, "fixture lacks installed music cue");
            encoded.resize(limit == UINT32_MAX ? source.size : std::min<std::uint64_t>(source.size, 65536));
            source.read(0, encoded.data(), encoded.size());
        }
        const auto be16 = [&](std::size_t n) { return unsigned(encoded[n]) * 256 + encoded[n + 1]; };
        const auto be32 = [&](std::size_t n) { return (be16(n) << 16) | be16(n + 2); };
        const auto header = be16(2) + 4, frames = std::min(limit, be32(12));
        check(header + (std::uint64_t(frames) + 31) / 32 * 36 <= encoded.size(), "incomplete reference ADX");
        check(be32(8) == 48000 && be16(16) == 500, "retail music coefficient profile drift");
        if (header >= 62 && be32(36) == 1) {
            loop_start = be32(40);
            loop_end = be32(48);
        }
        pcm.resize(frames * 2);
        for (unsigned channel = 0; channel < 2; ++channel) {
            int previous = static_cast<std::int16_t>(be16(24 + channel * 4));
            int older = static_cast<std::int16_t>(be16(26 + channel * 4));
            for (unsigned n = 0; n < frames; ++n) {
                const auto block = header + (n / 32) * 36 + channel * 18;
                const int scale = be16(block) + 1;
                const int nibble = (encoded[block + 2 + (n % 32) / 2] >> ((n & 1u) ? 0 : 4)) & 15;
                const int sample = std::clamp((nibble < 8 ? nibble : nibble - 16) * scale +
                                              ((7400 * previous - 3342 * older) >> 12), -32768, 32767);
                pcm[n * 2 + channel] = sample;
                older = previous;
                previous = sample;
            }
        }
    }

    int get(std::size_t n, unsigned channel) const {
        if (loop_end && n >= loop_end) n = loop_start + (n - loop_start) % (loop_end - loop_start);
        return n < pcm.size() / 2 ? pcm[n * 2 + channel] : 0;
    }
};

constexpr std::size_t music_tick = 32;
using MusicFrames = std::array<std::array<std::int32_t, 2>, music_tick>;

bool try_music(MusicFrames &result) {
    std::int32_t bus[music_tick][2]{};
    const bool ready = provider && provider(bus, music_tick);
    for (std::size_t i = 0; i < music_tick; ++i) result[i] = {bus[i][0], bus[i][1]};
    return ready;
}

MusicFrames next_music() {
    MusicFrames result;
    for (unsigned tries = 0; tries < 3000; ++tries) {
        if (try_music(result)) return result;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    throw std::runtime_error("retail stereo cue never produced its expected next block");
}

constexpr std::uint32_t audio_stack = 0x20000;

void prefetch_call(Cpu &cpu, std::uint32_t pc) {
    mono::prefetch(cpu, pc, [&] {
        set32(cpu.r[31], mono::prefetch_resume);
        cpu.pc = mono::prefetch_vblank | kUnwind;
        return false;
    });
}

void advance_prefetch(Cpu &cpu) {
    check(cpu.pc == (mono::prefetch_vblank | kUnwind) && cpu.r[31].w[0] == mono::prefetch_resume,
          "archive wait did not request the source VBlank call");
    // Fixture boundary: the generated retail 106C68 routine returns here
    // after a VBlank. No host sleep or I/O is owned by the hook itself.
    prefetch_call(cpu, mono::prefetch_resume);
}

void finish_prefetch(Cpu &cpu) {
    for (unsigned attempt = 0; attempt < 3000 && cpu.pc != done; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        advance_prefetch(cpu);
    }
    check(cpu.pc == done && cpu.r[29].w[0] == audio_stack, "archive prefetch did not return");
}

void prefetch(unsigned bank, unsigned cue, bool wait) {
    auto cpu = request(bank, cue, wait);
    set32(cpu.r[29], audio_stack);
    prefetch_call(cpu, mono::prefetch_entry);
    if (!wait) check(cpu.pc == done, "asynchronous prefetch waited for the archive");
    finish_prefetch(cpu);
}

void compare_music(const MusicFrames &actual, const MusicReference &cue, std::size_t frame,
                   const MusicReference *peer = nullptr, std::size_t peer_frame = 0) {
    for (std::size_t i = 0; i < music_tick; ++i)
        for (unsigned channel = 0; channel < 2; ++channel)
            check(actual[i][channel] == cue.get(frame + i, channel) +
                  (peer ? peer->get(peer_frame + i, channel) : 0), "stereo cue differs from the original ADX PCM");
}

struct ReleasePayload {
    static void open() { hold_payload = false; hold_payload.notify_all(); }
    ~ReleasePayload() { open(); }
};

void synchronous_prefix(std::string_view mode) {
    mono::initialize();
    const auto prior = payload_reads.load();
    if (mode == "error") fail_through_read = prior + 1;
    hold_payload = true;
    ReleasePayload release;
    auto cpu = request(1, 0, true);
    set32(cpu.r[29], audio_stack);
    cpu.r[16].d[0] = 0xdeadbeef56873124;
    cpu.r[17].d[0] = 0xfedcbabe10293847;
    cpu.r[18].d[0] = 0x764315a7be987654;
    prefetch_call(cpu, mono::prefetch_entry);
    wait_for_reads(prior + 1);
    // Serving three emulated boundaries must not wait on the held host read.
    for (unsigned tick = 0; tick < 3; ++tick) {
        advance_prefetch(cpu);
        check(cpu.pc != done && cpu.r[29].w[0] == audio_stack - 32,
              "archive admitted the caller before I/O completion");
    }
    check(payload_reads == prior + 1, "a suspended prefetch was issued twice");
    if (mode == "checkpoint") {
        ps2::state::Writer snapshot;
        mono::source_state(snapshot);
        ps2::state::Reader restore(snapshot.out.data(), snapshot.out.size());
        mono::source_state(restore);
        advance_prefetch(cpu);
        wait_for_reads(prior + 2);
    } else if (mode == "mount") {
        ++mount;
        advance_prefetch(cpu);
        check(cpu.pc == done, "old mount held the guest wait after retirement");
    }
    ReleasePayload::open();
    finish_prefetch(cpu);
    check(cpu.r[16].d[0] == 0xdeadbeef56873124 && cpu.r[17].d[0] == 0xfedcbabe10293847 &&
          cpu.r[18].d[0] == 0x764315a7be987654 && cpu.r[31].w[0] == done,
          "archive continuation lost a callee-saved register");
    if (mode == "ready" || mode == "checkpoint") {
        const auto after = payload_reads.load();
        // Now resident: no extra I/O and no unconditional frame of latency.
        auto hit = request(1, 0, true);
        set32(hit.r[29], audio_stack);
        prefetch_call(hit, mono::prefetch_entry);
        check(hit.pc == done && hit.r[29].w[0] == audio_stack && payload_reads == after,
              "a ready prefix unnecessarily waited for VBlank");
    }
    mono::reset();
}

void stalled_voice(bool timed, bool partial = false) {
    mono::initialize();
    start(1, 0);
    const auto slow = wait_for_audio();
    control(0, 1, 0);
    start(1, 1);
    const auto fast = wait_for_audio();
    check(slow != fast && fast != Output{}, "fixture needs distinguishable cues");
    mono::initialize();
    const auto prior = payload_reads.load();
    ReleasePayload release;
    held_offset = 2048; // first SSE member
    hold_payload = true;
    prefetch(1, 0, false);
    wait_for_reads(prior + 1);
    const auto begin = std::chrono::steady_clock::now();
    std::jthread timer;
    if (timed) timer = std::jthread([begin] {
        std::this_thread::sleep_until(begin + std::chrono::milliseconds(100));
        ReleasePayload::open();
    });
    start(1, 0);
    start(1, 0); // two playback consumers join the same incomplete prefix
    control(1, 1, 0);
    if (partial) {
        // This new speculation queues behind the held member. Playback can
        // claim its own cold prefix immediately, even though A is still live.
        prefetch(1, 1, false);
    }
    start(1, 1); // replace one of those waiters, leaving the other one paused
    check(wait_for_audio() == fast, "an independent AFS voice lost its first samples");
    const auto first = std::chrono::steady_clock::now() - begin;
    const bool before_release = hold_payload.load();
    control(0, 1, 1);
    if (timed) timer.join();
    else check(before_release, "AFS voice waited for an unrelated member");
    ReleasePayload::open();
    control(2, 1, 0);
    check(wait_for_audio() == slow, "paused dependent voice lost its first samples");
    const auto total = std::chrono::steady_clock::now() - begin;
    // Each surviving partial cue reads its prefix and its own mutable suffix.
    check(payload_reads == prior + (partial ? 4 : 2), "unexpected AFS prefix or suffix read");
    if (partial) {
        control(0, 1, 0);
        const auto before = payload_reads.load();
        start(1, 1);
        check(wait_for_audio() == fast && payload_reads == before + 1,
              "partial prefetch reused a mutable suffix on replay");
    }
    mono::reset();
    held_offset = 0;
    if (timed)
        std::printf("voice_ms=%.3f before_release=%d both_ms=%.3f\n",
                    std::chrono::duration<double, std::milli>(first).count(), before_release,
                    std::chrono::duration<double, std::milli>(total).count());
}

void failed_prefix_keeps_demand_reads() {
    mono::initialize();
    start(1, 0);
    const auto expected = wait_for_audio();
    mono::initialize();
    const auto before = payload_reads.load();
    held_offset = 2048;
    hold_payload = true;
    ReleasePayload release;
    fail_through_read = before + 2; // speculative prefix and one demand read
    prefetch(1, 0, false);
    wait_for_reads(before + 1);
    start(1, 0);
    start(1, 0);
    ReleasePayload::open();
    check(wait_for_audio() == expected && payload_reads == before + 3,
          "a failed prefix suppressed the second voice's recovery read");
    mono::reset();
    held_offset = 0;
}

void replace_blocked_voice() {
    mono::initialize();
    start(1, 1);
    const auto expected = wait_for_audio();
    mono::initialize();
    const auto prior = payload_reads.load();
    held_offset = 2048;
    hold_payload = true;
    ReleasePayload release;
    start(1, 0); // A's physical I/O is already running
    wait_for_reads(prior + 1);
    mono::heartbeat();
    start(1, 2);
    check(wait_for_audio() != Output{}, "other voice failed to start");
    control(1, 1, 2);
    start(1, 1); // C replaces A, the other physical reader is available
    check(wait_for_audio() == expected, "a withdrawn AFS request held its replacement");
    ReleasePayload::open();
    mono::reset();
    held_offset = 0;
}

void check_held_refill(const MusicReference &reference) {
    // Hold the first real disk demand after the prepared start.
    // The worker must be able to publish the normal second block
    // before it needs the next window, not wait on I/O for it.
    start(0, 61);
    for (std::size_t n = 0; n < 4096; n += music_tick)
        compare_music(next_music(), reference, n);
    check(first_block.blocked.try_acquire_for(std::chrono::seconds(3)), "refill read not held");
    std::size_t delivered = 0;
    for (std::size_t n = 4096; n < 8192; n += music_tick) {
        MusicFrames tick;
        if (!try_music(tick)) break;
        compare_music(tick, reference, n);
        delivered += music_tick;
    }
    first_block.resume.release();
    std::cout << "cue 61 with held I/O: " << delivered << "/4096 second block frames\n";
    check(delivered == 4096, "first refill stalled the second PCM block");
    for (std::size_t n = 8192; n < 12288; n += music_tick)
        compare_music(next_music(), reference, n);
}

void check_music_tail() {
    std::ifstream track(audio_root / "music.adx", std::ios::binary);
    fixture_music.assign(std::istreambuf_iterator<char>(track), {});
    const MusicReference reference(120);
    const auto frames = reference.pcm.size() / 2;
    mono::initialize();
    using namespace at1_native_music;
    check(configure_original_cue_witness(retail_sha256, 120, true), "failed to enable cue witness");
    start(0, 120);
    for (std::size_t n = 0; n < frames; n += music_tick)
        compare_music(next_music(), reference, n);
    MusicFrames tail{};
    check(!try_music(tail) && tail == MusicFrames{}, "finite track continued past its final sample");
    const auto witness = original_cue_witness_stats();
    check(witness.headers == 1 && witness.frames == frames && witness.blocks == (frames + 4095) / 4096 &&
          witness.native_adx_blocks == (frames + 31) / 32 && !witness.rejected,
          "finite track counted stale PCM, padding or an empty refill");
    disable_original_cue_witness();
    mono::reset();
}

void check_damaged_handoff() {
    std::ifstream track(audio_root / "music.adx", std::ios::binary);
    fixture_music.assign(std::istreambuf_iterator<char>(track), {});
    const MusicReference original(61);
    check(iop::native_music::configure_game_lossless(at1_native_music::retail_sha256,
          audio_root / "damaged.txt"), "lossless header was not accepted");
    mono::initialize();
    start(0, 61);
    constexpr unsigned saved = 8192 + music_tick;
    const auto verify = [&](unsigned first, unsigned end) {
        for (auto frame = first; frame < end; frame += music_tick) {
            const auto tick = next_music();
            if (frame < 12288) {
                for (const auto &sample : tick)
                    check(sample[0] == 101 && sample[1] == -202, "early fallback before damaged page");
            } else compare_music(tick, original, frame);
        }
    };
    verify(0, saved);
    control(1, 0, 61);
    state::Writer snapshot;
    mono::source_state(snapshot);
    control(2, 0, 61);
    verify(saved, 16384);
    state::Reader restore(snapshot.out.data(), snapshot.out.size());
    mono::source_state(restore);
    MusicFrames paused{};
    check(!try_music(paused) && paused == MusicFrames{}, "restored HD cue ignored pause");
    control(2, 0, 61);
    verify(saved, 16384);
    mono::reset();
    iop::native_music::disable_game_lossless();
}

void check_first_block(std::string_view phase) {
    std::ifstream track(audio_root / "music.adx", std::ios::binary);
    fixture_music.assign(std::istreambuf_iterator<char>(track), {});
    const MusicReference reference(61);
    if (phase == "pack-prefetch" || phase == "pack-ready") {
        check(iop::native_music::configure_game_lossless(at1_native_music::retail_sha256,
              audio_root / "partial.txt"), "partial music pack did not load");
        phase.remove_prefix(5);
    }
    first_block.mode = phase;
    const bool resident = phase == "prefetch" || phase == "ready";
    mono::initialize();
    if (phase == "prefetch") prefetch(0, 61, true);
    else if (phase == "delay")
        check(first_block.pending.try_acquire_for(std::chrono::seconds(3)), "startup read not held");
    else
        check(first_block.prepared.try_acquire_for(std::chrono::seconds(3)), "no startup read");
    if (phase == "refill") {
        check_held_refill(reference);
        mono::reset();
        return;
    }
    if (phase == "remount") {
        ++mount;
        mono::initialize(); // the previous installation's bytes cannot serve this request
    }
    // The outgoing field track's read cannot be interrupted. A new
    // command on the same lane must not wait for that read, nor for
    // another worker to decode a prefix it already owns.
    start(0, 120);
    check(first_block.blocked.try_acquire_for(std::chrono::seconds(3)), "outgoing read not held");
    start(0, 61);
    std::array<MusicFrames, 7> first{};
    unsigned skipped = 0;
    for (auto &tick : first)
        if (!try_music(tick)) skipped += music_tick;
    first_block.resume.release();
    std::cout << "cue 61: missed " << skipped << "/224 startup frames\n";
    check(skipped == (resident ? 0 : 7 * music_tick), "incorrect initial ADX admission");
    std::size_t frame = 0;
    for (const auto &tick : first) {
        if (resident) {
            compare_music(tick, reference, frame);
            frame += music_tick;
        } else check(tick == MusicFrames{}, "short prefix leaked partial PCM");
    }
    for (; frame < 3 * 4096; frame += music_tick)
        compare_music(next_music(), reference, frame);
    if (phase == "delay") {
        // Normal demand must complete even while preparation is stuck.
        first_block.finish.release();
        check(first_block.prepared.try_acquire_for(std::chrono::seconds(3)), "startup read did not retire");
    }
    mono::reset();
}

void check_retail_starts() {
    first_block.mode = "retail";
    mono::initialize();
    check(first_block.prepared.try_acquire_for(std::chrono::seconds(10)), "no installed music starts");
    for (unsigned cue = 0; cue < 121; ++cue) {
        const MusicReference reference(cue, 8192);
        start(0, cue);
        for (std::size_t frame = 0; frame < 4096; frame += music_tick) {
            MusicFrames tick;
            check(try_music(tick), "installed music start missed the mixer");
            compare_music(tick, reference, frame);
        }
        // Check the hand-off from the play command to the serial worker;
        // the deterministic I/O gate separately checks its read deadline.
        for (std::size_t frame = 4096; frame < 8192; frame += music_tick)
            compare_music(next_music(), reference, frame);
        control(0, 0, cue);
    }
    mono::reset();
}

void check_music(std::span<char *> manifests) {
    const MusicReference field(120), event(45);
    check(field.pcm.size() / 2 == 177882 && event.loop_end % 32 != 0, "retail music fixture drift");
    mono::initialize();
    using namespace at1_native_music;
    check(!configure_original_cue_witness("wrong ELF", 120, true), "QA accepted an unverified source");
    check(!configure_original_cue_witness(retail_sha256, 121, true), "QA accepted an out-of-range archive cue");
    check(configure_original_cue_witness(retail_sha256, 120, true), "native QA did not admit its selected cue");
    check(!configure_original_cue_witness(retail_sha256, 45, true), "QA admitted a second cue");
    const auto reads = music_reads.load();
    prefetch(0, 120, false);
    prefetch(0, 120, true);
    check(music_reads.load() == reads + 1, "sync waiter reissued an existing async cue read");
    start(0, 120);
    compare_music(next_music(), field, 0);
    check(music_reads.load() == reads + 1, "music cue discarded its prepared file range");
    control(1, 0, 120);
    start(0, 45);
    compare_music(next_music(), event, 0);
    control(2, 0, 120);
    compare_music(next_music(), event, music_tick, &field, music_tick);
    control(0, 0, 120);
    const auto witness = original_cue_witness_stats();
    check(witness.starts == 1 && witness.stops == 1 && witness.headers == 1 && witness.blocks == 1 &&
          witness.frames == 2 * music_tick && witness.native_adx_blocks == 2 && !witness.rejected,
          "native QA selected a peer cue or counted queued frames");
    disable_original_cue_witness();

    std::size_t frame = 2 * music_tick;
    for (; frame < event.loop_end + 2 * music_tick; frame += music_tick)
        compare_music(next_music(), event, frame);
    ps2::state::Writer snapshot;
    mono::source_state(snapshot);
    const auto before = next_music();
    ps2::state::Reader restore(snapshot.out.data(), snapshot.out.size());
    mono::source_state(restore);
    check(next_music() == before, "loop checkpoint lost the held decoder position");
    control(0, 0, 45);
    start(0, 120);
    for (std::size_t n = 0; n < field.pcm.size() / 2; n += music_tick)
        compare_music(next_music(), field, n);
    std::int32_t bus[music_tick][2]{};
    check(!provider(bus, music_tick), "finite retail track did not retire after its last frame");
    for (const auto *manifest : manifests) {
        check(iop::native_music::configure_game_lossless(
              "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15", manifest),
              "valid lossless catalog did not load");
        check(!configure_original_cue_witness(retail_sha256, 120, true), "original QA admitted a soundtrack override");
        start(0, 120);
        const auto replaced = next_music();
        for (std::size_t n = 0; n < music_tick; ++n)
            check(replaced[n][0] == 1000 + static_cast<int>(n) && replaced[n][1] == -3000 - static_cast<int>(n),
                  "native lossless source lost L/R sample identity");
        control(0, 0, 120);
        start(0, 45);
        compare_music(next_music(), event, 0);
        control(0, 0, 45);
        const auto counts = at1_native_music::archive_replacement;
        check(counts.headers == 1 && counts.blocks == 1 && counts.frames == music_tick && counts.rejected == 1,
              "lossless witness counted a rejected or queued cue as played");
    }
    iop::native_music::disable_game_lossless();
    mono::reset();
}
}

namespace ps2 {
std::uint8_t g_ram[kRamSize]{};
std::uint8_t g_spr[kScratchpadSize]{};
std::uint64_t slow_ld64(std::uint32_t) { throw std::logic_error("unexpected fixture load"); }
void slow_st64(std::uint32_t, std::uint64_t) { throw std::logic_error("unexpected fixture store"); }
void iop::spu2::set_native_stream_input(NativeStreamInput callback) { provider = callback; }
std::uint64_t disc::mount_revision() { return ::mount; }
bool disc::native_read_current(std::uint64_t this_mount) { return this_mount == ::mount; }
disc::NativeFile disc::open_native_file(const std::string &name) {
    std::filesystem::path relative = name;
    if (name.starts_with("VPACK/")) relative = std::filesystem::path("voice") / relative.filename();
    else relative = relative.lexically_relative("SOUND");
    const auto path = audio_root / relative;
    auto file = std::make_shared<std::ifstream>(path, std::ios::binary);
    if (!*file) return {};
    return {::mount, std::filesystem::file_size(path), [file, cursor = std::make_shared<std::mutex>(), opened_mount = ::mount]
            (std::uint64_t offset, void *memory, std::size_t bytes) {
        // Production uses positioned reads. Protect only this fixture's
        // shared ifstream cursor; the injected delay belongs to one member.
        {
            std::lock_guard lock(*cursor);
            file->clear();
            file->seekg(offset);
            file->read(static_cast<char *>(memory), bytes);
            if (!*file) throw std::runtime_error("short fixture component read");
        }
        if (offset > 0) {
            const auto ordinal = ++payload_reads;
            if (gate_voice_restore && (offset==2048 || offset==4096)) {
                voice_restore_entered.release();
                check(voice_restore_release[offset==2048?0:1].try_acquire_for(std::chrono::seconds(5)), "unreleased voice restore gate");
                if (offset==2048 && fail_first_restore)
                    throw std::runtime_error("first active voice read failed");
            }
            if (!held_offset || held_offset == offset) hold_payload.wait(true);
            if (ordinal <= fail_through_read.load()) throw std::runtime_error("injected AFS read failure");
            if (opened_mount == truncate_mount.load() && truncate_payload.exchange(false))
                throw std::runtime_error("short installed ADX read");
        }
    }};
}

disc::StreamBank disc::prepare_stream_bank() {
    if (first_block.mode.empty() || first_block.mode == "prefetch" ||
        (first_block.mode == "remount" && ::mount != 1)) return {};
    // The scan's lease is released after publication, independent of order.
    auto done = std::shared_ptr<void>(nullptr, [](void *) { first_block.prepared.release(); });
    return [generation = ::mount, done](std::uint32_t index) -> NativeFile {
        if (first_block.mode == "retail") {
            auto source = installed.open_stream_member(index);
            source.mount = generation;
            return source;
        }
        if (index != 61) return {};
        return {generation, fixture_music.size(), [](std::uint64_t at, void *memory, std::size_t bytes) {
            check(at == 0 && bytes <= fixture_music.size(), "invalid startup read");
            if (first_block.mode == "delay") {
                first_block.pending.release();
                check(first_block.finish.try_acquire_for(std::chrono::seconds(5)), "unreleased startup read");
            }
            if (first_block.mode == "error") throw std::runtime_error("unavailable speculative prefix");
            std::memcpy(memory, fixture_music.data(), bytes);
        }};
    };
}

disc::NativeFile disc::open_native_stream_member(std::uint32_t index) {
    if (!fixture_music.empty()) {
        const auto *track = index == 77 && !fixture_replacement_music.empty() ? &fixture_replacement_music : &fixture_music;
        return {::mount, track->size(), [index, track](std::uint64_t at, void *memory, std::size_t bytes) {
            check(at <= track->size() && bytes <= track->size() - at, "music extent");
            const auto delay = restore_delay.load();
            if ((delay == RestoreDelay::both_cues && !at) ||
                (delay == RestoreDelay::second_page && at >= 65536)) {
                restore_read.release();
                check(restore_release.try_acquire_for(std::chrono::seconds(5)),
                      "fixture failed to release checkpoint read");
            }
            const auto held = first_block.mode == "refill" ? 61u : 120u;
            if (!first_block.mode.empty() && index == held && first_block.reads.fetch_add(1) == 0) {
                first_block.blocked.release();
                check(first_block.resume.try_acquire_for(std::chrono::seconds(5)), "unreleased music gate");
            }
            if (startup_music.enabled) {
                // The event lane's first read or second page is deliberately
                // held. The field cue is a separate live playback owner.
                if (index == 45 && startup_music.event_reads.fetch_add(1) ==
                        unsigned(startup_music.refill)) {
                    startup_music.entered.release();
                    check(startup_music.resume.try_acquire_for(std::chrono::seconds(15)),
                          "fixture failed to release event music read");
                }
                if (index == 61 && !at && startup_music.field_headers.fetch_add(1) == 0)
                    startup_music.field_entered.release();
            }
            if (cancelled_music.enabled) {
                if (index == 120) {
                    if (!at && cancelled_music.headers.fetch_add(1) == 0) {
                        cancelled_music.header_started.release();
                        check(cancelled_music.release_header.try_acquire_for(std::chrono::seconds(5)),
                              "fixture failed to release cancelled music header");
                    }
                    if (at >= 65536) ++cancelled_music.payloads;
                } else if (index == 77 && cancelled_music.replacement_reads.fetch_add(1) == 0) {
                    cancelled_music.replacement_started.release();
                }
            }
            if (gate_replaced_music && index == 120 && ++replaced_music_reads == 1) {
                replaced_read.release();
                check(release_replaced_read.try_acquire_for(std::chrono::seconds(5)),
                      "fixture failed to release the replaced music cue");
            }
            if (gate_music_refill && music_reads.load() == 1) {
                second_page.release();
                check(release_page.try_acquire_for(std::chrono::seconds(5)), "fixture failed to release music read");
            }
            if (gate_music_refill && music_reads.load() == 2) loop_read.release();
            std::memcpy(memory, track->data() + at, bytes);
            ++music_reads;
        }};
    }
    auto source = installed.open_stream_member(index);
    if (!source.read) return {};
    source.mount = ::mount;
    source.read = [read = std::move(source.read)](std::uint64_t at, void *memory, std::size_t bytes) {
        read(at, memory, bytes);
        ++music_reads;
    };
    return source;
}
}

int main(int argc, char **argv) {
    try {
        if (argc == 4 && std::string_view(argv[1]) == "--parallel-voice-restore") {
            audio_root=argv[2];
            std::ifstream track(audio_root/"music.adx",std::ios::binary);
            fixture_music.assign(std::istreambuf_iterator<char>(track),{});
            const bool fail=std::string_view(argv[3])=="fail-first";
            const bool truncated=std::string_view(argv[3])=="truncated";
            mono::initialize();
            start(1,0); wait_for_audio();
            control(1,1,0); start(1,1); wait_for_audio(); control(2,1,0);
            for(unsigned i=0;i<1000 && payload_reads.load()<2;++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            check(payload_reads.load()>=2,"initial mono reads absent");
            (void)next();
            start(0,120);
            for(unsigned i=0;i<1000 && music_reads.load()<2;++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            check(music_reads.load()>=2,"initial music not published");
            state::Writer checkpoint;mono::source_state(checkpoint);
            const auto baseline=next_music();
            gate_voice_restore=true;fail_first_restore=fail;
            restore_delay.store(RestoreDelay::both_cues);
            std::exception_ptr failure;
            std::binary_semaphore request_done(0);
            std::jthread request([&]{
                try {
                    const auto size=checkpoint.out.size()-(truncated?1u:0u);
                    state::Reader restore(checkpoint.out.data(),size);
                    mono::source_state(restore);
                } catch (...) {failure=std::current_exception();}
                request_done.release();
            });
            const auto first=voice_restore_entered.try_acquire_for(std::chrono::seconds(2));
            const auto second=!truncated && voice_restore_entered.try_acquire_for(std::chrono::seconds(1));
            const auto music=restore_read.try_acquire_for(std::chrono::seconds(1));
            voice_restore_release[0].release();
            const auto aborted_early=fail && first && second && music &&
                request_done.try_acquire_for(std::chrono::seconds(1));
            voice_restore_release[1].release();restore_release.release();
            request.join();
            gate_voice_restore=false;fail_first_restore=false;restore_delay.store(RestoreDelay::none);
            if (truncated)
                check(!first && !second && !music,"invalid serialized lane started media I/O");
            else check(first && second && music,"restore serialized mono/music reads");
            if(fail || truncated) {
                check(bool(failure),"invalid active audio did not propagate failure");
                if(fail) check(aborted_early,"failed voice waited for unrelated held readers");
                state::Reader rollback(checkpoint.out.data(),checkpoint.out.size());
                mono::source_state(rollback);
            } else if(failure)std::rethrow_exception(failure);
            check(next_music()==baseline,"checkpoint/rollback changed mixed PCM");
            mono::reset();
            return 0;
        }
        if (argc == 4 && std::string_view(argv[1]) == "--stalled-music-restore") {
            audio_root = argv[2];
            std::ifstream track(audio_root / "music.adx", std::ios::binary);
            fixture_music.assign(std::istreambuf_iterator<char>(track), {});
            check(!fixture_music.empty(), "missing music fixture");
            const bool two_cues = std::string_view(argv[3]) == "both-cues";
            const MusicReference reference(120);
            mono::initialize();
            start(0, 120);
            if (two_cues) start(0, 45);
            state::Writer checkpoint;
            mono::source_state(checkpoint);
            // A second-page read proves that lane's first chunk is public.
            const auto prior_reads = two_cues ? 4u : 2u;
            for (unsigned attempt = 0; attempt < 3000 && music_reads.load() < prior_reads; ++attempt)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            check(music_reads.load() >= prior_reads, "initial lanes did not publish their first chunks");
            // File reads can finish independently of PCM publication. Both
            // first chunks precede the second-page reads above, so compare
            // them mixed. At the second-chunk boundary, validate each lane
            // independently: next_music waits for any playable lane, not both.
            // A simultaneous second-chunk publication is not a restore contract.
            for (unsigned frame = 0; frame < 4096; frame += music_tick)
                compare_music(next_music(), reference, frame, two_cues ? &reference : nullptr, frame);
            if (two_cues) control(1, 0, 45);
            compare_music(next_music(), reference, 4096);
            if (two_cues) {
                control(1, 0, 120);
                control(2, 0, 45);
                compare_music(next_music(), reference, 4096);
                control(2, 0, 120);
            }
            restore_delay.store(two_cues ? RestoreDelay::both_cues : RestoreDelay::second_page);
            std::binary_semaphore restored(0);
            std::exception_ptr failure;
            std::jthread request([&] {
                try {
                    state::Reader snapshot(checkpoint.out.data(), checkpoint.out.size());
                    mono::source_state(snapshot);
                } catch (...) {
                    failure = std::current_exception();
                }
                restored.release();
            });
            const auto arrived = restore_read.try_acquire_for(std::chrono::seconds(3));
            const auto peer_arrived = two_cues && restore_read.try_acquire_for(std::chrono::seconds(1));
            const auto early = !two_cues && restored.try_acquire_for(std::chrono::seconds(1));
            restore_delay.store(RestoreDelay::none);
            restore_release.release(two_cues ? 2 : 1);
            request.join();
            if (failure) std::rethrow_exception(failure);
            check(arrived && (two_cues ? peer_arrived : early),
                  "restore serialized independent I/O or waited for a refill");
            compare_music(next_music(), reference, 0, two_cues ? &reference : nullptr, 0);
            mono::reset();
            return 0;
        }
        if (argc == 4 && std::string_view(argv[1]) == "--synchronous-prefix") {
            audio_root = argv[2];
            synchronous_prefix(argv[3]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--damaged-handoff") {
            audio_root = argv[2];
            check_damaged_handoff();
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--music-tail") {
            audio_root = argv[2];
            check_music_tail();
            return 0;
        }
        if (argc == 4 && std::string_view(argv[1]) == "--first-music-block") {
            audio_root = argv[2];
            check_first_block(argv[3]);
            return 0;
        }
        if (argc == 4 && std::string_view(argv[1]) == "--music-start-isolation") {
            audio_root = argv[2];
            const std::string_view phase = argv[3];
            check(phase == "header" || phase == "refill", "unknown music startup gate");
            std::ifstream track(audio_root / "music.adx", std::ios::binary);
            fixture_music.assign(std::istreambuf_iterator<char>(track), {});
            const MusicReference reference(61);
            startup_music.enabled = true;
            startup_music.refill = phase == "refill";
            mono::initialize();
            struct ReleaseEvent {
                bool held = true;
                void release() {
                    if (held) { held = false; startup_music.resume.release(); }
                }
                ~ReleaseEvent() { release(); }
            } release;
            start(0, 45);
            check(startup_music.entered.try_acquire_for(std::chrono::seconds(3)),
                  "event music did not enter the gated archive read");
            // Pause, not stop: the event stream remains live and its in-flight
            // read cannot be cured by cancellation of an orphan.
            control(1, 0, 45);
            start(0, 61);
            check(startup_music.field_entered.try_acquire_for(std::chrono::seconds(3)),
                  "field startup is blocked by the independent event lane");
            // Real mixer + native decoder, while the other lane is still held.
            compare_music(next_music(), reference, 0);
            control(0, 0, 45);
            release.release();
            for (std::size_t frame = music_tick; frame < 3 * 4096; frame += music_tick)
                compare_music(next_music(), reference, frame);
            state::Writer saved;
            mono::source_state(saved);
            state::Reader restore(saved.out.data(), saved.out.size());
            mono::source_state(restore);
            compare_music(next_music(), reference, 3 * 4096);
            mono::reset();
            std::cout << "music startup isolation " << phase << ": exact PCM and restore PASS\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--replace-music-read") {
            audio_root = argv[2];
            std::ifstream track(audio_root / "music.adx", std::ios::binary);
            fixture_music.assign(std::istreambuf_iterator<char>(track), {});
            const MusicReference reference(77);
            gate_replaced_music = true;
            mono::initialize();
            start(0, 120);
            check(replaced_read.try_acquire_for(std::chrono::seconds(3)), "first cue did not enter its reader");
            control(0, 0, 120);
            start(0, 77);
            release_replaced_read.release();
            // Both cues select the same field slot and therefore the same
            // physical worker. Once the new cue is audible, the old invocation
            // has returned; it has no consumer for a second page/decode.
            compare_music(next_music(), reference, 0);
            check(replaced_music_reads == 1, "replaced cue continued reading abandoned PCM chunks");
            compare_music(next_music(), reference, music_tick);
            mono::reset();
            return 0;
        }
        if (argc == 4 && std::string_view(argv[1]) == "--cancelled-music") {
            audio_root = argv[2];
            const std::string_view transition = argv[3];
            const bool prefix = transition == "shared-prefix";
            {
                std::ifstream track(audio_root / "music.adx", std::ios::binary);
                fixture_music.assign(std::istreambuf_iterator<char>(track), {});
                std::ifstream replacement(audio_root / "replacement.adx", std::ios::binary);
                fixture_replacement_music.assign(std::istreambuf_iterator<char>(replacement), {});
            }
            const MusicReference reference(prefix ? 120 : 77);
            cancelled_music.enabled = true;
            mono::initialize();
            if (prefix) prefetch(0, 120, false);
            start(0, 120);
            check(cancelled_music.header_started.try_acquire_for(std::chrono::seconds(3)),
                  "old music request never entered its header read");
            // Both cues select the same stereo slot. The held header ends at
            // 64 KiB; any PCM decode of the old cue needs another file read.
            if (transition == "stop" || prefix) control(0, 0, 120);
            else if (transition == "reset") mono::initialize();
            else check(transition == "replace", "unknown music cancellation transition");
            start(0, prefix ? 120 : 77);
            // This slot's worker is still blocked. Seven missed mixer ticks
            // must leave the bus untouched and the first PCM frame unconsumed.
            bool silent = provider != nullptr;
            for (unsigned tick = 0; tick < 7; ++tick) {
                std::int32_t bus[music_tick][2]{};
                if (provider && provider(bus, music_tick)) silent = false;
                for (const auto &frame : bus)
                    if (frame[0] || frame[1]) silent = false;
            }
            cancelled_music.release_header.release();
            check(silent, "unready replacement contributed audio before its first block");
            if (prefix) {
                // The cancelled stream cannot strand a shared prefix in its
                // reading state or discard it before its next real consumer.
                prefetch(0, 120, true);
                check(cancelled_music.headers == 1, "replacement reread the shared music prefix");
            } else {
                check(cancelled_music.replacement_started.try_acquire_for(std::chrono::seconds(3)),
                      "replacement music request remained behind cancelled work");
                check(cancelled_music.payloads == 0, "cancelled music decoded private PCM after its header read");
            }
            for (unsigned frame = 0; frame < 3 * 4096; frame += music_tick)
                compare_music(next_music(), reference, frame);
            if (prefix)
                check(cancelled_music.payloads == 1, "cancelled music consumed a shared prefix for private PCM");
            // Replacement keeps both refill credits and a restorable cursor.
            state::Writer saved;
            mono::source_state(saved);
            state::Reader restore(saved.out.data(), saved.out.size());
            mono::source_state(restore);
            compare_music(next_music(), reference, 3 * 4096);
            mono::reset();
            std::cout << "music cancellation " << transition << ": exact replacement, refill and restore PASS\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--mono-resampling") {
            audio_root = argv[2];
            std::vector<std::int16_t> pcm;
            const auto rate = iop::native_adx::decode_mono(member(audio_root / "SSE/SSE.AFS", 0), pcm);
            check(rate == 24000 || rate == 44100, "invalid mono fixture");
            constexpr unsigned one = 1u << 15;
            const auto step = rate * one / 48000;
            const auto extent = (pcm.size() * one + step - 1) / step + (rate == 24000);
            const auto verify = [&](const Output &actual, std::size_t start, std::size_t count) {
                for (std::size_t i = 0; i < count; ++i) {
                    const auto frame = start + i;
                    int sample = 0;
                    if (frame < extent) {
                        const auto index = frame * step / one;
                        const auto fractional = int(frame * step % one);
                        sample = index ? pcm[index - 1] : 0;
                        if (fractional) sample += ((pcm[index] - sample) * fractional) >> 15;
                    }
                    check(actual[i] == ((sample * 180) >> 8), "resampled mono samples differ");
                }
            };
            mono::initialize();
            start(1, 0);
            verify(wait_for_audio(), 0, batch);
            for (std::size_t frame = batch, partition = 0; frame < extent; ++partition) {
                constexpr std::array requests{1, 48, 3, 2, 19, 47, 21};
                const auto count = requests[partition % requests.size()];
                Output response{};
                check(emit_mono(response.data(), count), "cue ended before final carry");
                verify(response, frame, count);
                frame += count;
            }
            check(silent(), "mono emitted samples past the last carry");
            mono::reset();
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--partial-prefix") {
            audio_root = argv[2];
            stalled_voice(false, true);
            replace_blocked_voice();
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--benchmark-stalled-voice") {
            audio_root = argv[2];
            stalled_voice(true);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--music-refill") {
            audio_root = argv[2];
            std::ifstream track(audio_root / "music.adx", std::ios::binary);
            fixture_music.assign(std::istreambuf_iterator<char>(track), {});
            const MusicReference reference(120);
            gate_music_refill = true;
            mono::initialize();
            start(0, 120);
            check(second_page.try_acquire_for(std::chrono::seconds(3)), "second page was not requested");
            for (unsigned frame = 0; frame < 4096; frame += music_tick)
                compare_music(next_music(), reference, frame);
            release_page.release();
            // The previous call consumed the first chunk. Do not poll the mixer
            // while the decoder finishes its already-running second-chunk read.
            check(loop_read.try_acquire_for(std::chrono::seconds(3)), "returned music credit lost during active read");
            for (unsigned frame = 4096; frame < 3 * 4096; frame += music_tick)
                compare_music(next_music(), reference, frame);
            state::Writer saved;
            mono::source_state(saved);
            state::Reader restore(saved.out.data(), saved.out.size());
            mono::source_state(restore);
            compare_music(next_music(), reference, 3 * 4096);
            mono::reset();
            return 0;
        }
        const bool timed_stall = argc == 3 && std::string_view(argv[1]) == "--benchmark-stalled-archive";
        if (timed_stall || (argc == 3 && std::string_view(argv[1]) == "--stalled-archive")) {
            audio_root = argv[2];
            std::ifstream track(audio_root / "music.adx", std::ios::binary);
            fixture_music.assign(std::istreambuf_iterator<char>(track), {});
            check(!fixture_music.empty(), "expected a stereo ADX fixture");
            const MusicReference reference(120);
            mono::initialize();

            // Keep a real AFS payload unavailable until the mixer has consumed
            // more than its existing two stereo chunks (including a refill).
            struct Release {
                ~Release() { hold_payload = false; hold_payload.notify_all(); }
            } release;
            hold_payload = true;
            prefetch(1, 0, false);
            wait_for_reads(1);
            const auto begin = std::chrono::steady_clock::now();
            std::jthread timer;
            if (timed_stall) {
                timer = std::jthread([begin] {
                    std::this_thread::sleep_until(begin + std::chrono::milliseconds(100));
                    hold_payload = false;
                    hold_payload.notify_all();
                });
            }
            start(0, 120);
            double first_ms = 0;
            unsigned frames_while_blocked = 0;
            for (unsigned frame = 0; frame < 3 * 4096; frame += music_tick) {
                const auto samples = next_music();
                if (!frame) first_ms = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - begin).count();
                if (hold_payload.load()) frames_while_blocked += music_tick;
                for (unsigned n = 0; n < samples.size(); ++n)
                    for (unsigned c = 0; c < 2; ++c)
                        check(samples[n][c] == reference.get(frame + n, c), "stalled archive changed music");
            }
            control(0, 0, 120);
            if (timed_stall) timer.join();
            else check(frames_while_blocked == 3 * 4096, "dependent audio escaped the held AFS gate");
            hold_payload = false;
            hold_payload.notify_all();
            prefetch(1, 0, true);
            check(payload_reads == 1, "prefetch was issued twice");
            start(1, 0);
            check(wait_for_audio() != Output{}, "stalled mono cue lost its PCM");
            mono::reset();
            if (!timed_stall) {
                stalled_voice(false);
                failed_prefix_keeps_demand_reads();
                // Restore waits for the selected stereo position. The previous
                // timeline's outstanding AFS prefix cannot hold that dependency.
                mono::initialize();
                start(0, 120);
                next_music();
                hold_payload = true;
                const auto prior_reads = payload_reads.load();
                prefetch(1, 1, false);
                wait_for_reads(prior_reads + 1);
                state::Writer saved;
                mono::source_state(saved);
                state::Reader restore(saved.out.data(), saved.out.size());
                mono::source_state(restore);
                const auto resumed = next_music();
                for (unsigned n = 0; n < resumed.size(); ++n)
                    for (unsigned c = 0; c < 2; ++c)
                        check(resumed[n][c] == reference.get(music_tick + n, c),
                              "blocked archive changed the restored playback position");
                mono::reset();
            }
            const double total_ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - begin).count();
            if (timed_stall)
                std::printf("first_pcm_ms=%.3f frames_before_release=%u both_complete_ms=%.3f\n",
                            first_ms, frames_while_blocked, total_ms);
            return 0;
        }
        const bool retail = argc == 4 && std::string_view(argv[1]) == "--benchmark-retail";
        if (retail || (argc == 4 && std::string_view(argv[1]) == "--benchmark-replay")) {
            audio_root = argv[2];
            const auto begin_route = std::chrono::steady_clock::now();
            mono::initialize();
            const auto mounted = std::chrono::steady_clock::now() - begin_route;
            std::cout << "mono_initialize_ms " << std::chrono::duration<double, std::milli>(mounted).count() << '\n';
            constexpr std::size_t restarts = 300;
            // At 131,072 samples the complete decoded+encoded working sets
            // for these three routes are 1.60 MiB, 0.32 MiB and 20.50 MiB.
            constexpr std::array cue_counts{5u, 1u, 64u};
            constexpr std::array labels{"mono_rotating_ms ", "mono_replay_ms ", "mono_over_budget_ms "};
            // SSE cue zero opens with silence. Publish its attack as well as the
            // first callback so equal output is an audible witness on retail.
            const unsigned callbacks = retail ? 16 : 1;
            std::vector<Output> rendered(cue_counts.size() * restarts * callbacks);
            auto replay = [&](unsigned cues, std::span<Output> output) {
                for (unsigned i = 0; i < restarts; ++i) {
                    const auto cue = i % cues;
                    auto out = output.subspan(i * callbacks, callbacks);
                    start(1, cue);
                    while (!emit_mono(out.front().data(), out.front().size())) std::this_thread::yield();
                    for (auto &more : out.subspan(1))
                        check(emit_mono(more.data(), more.size()), "cue ended before its output witness");
                    control(0, 1, cue);
                }
            };
            for (unsigned pass = 0; pass < cue_counts.size(); ++pass) {
                const auto begin = std::chrono::steady_clock::now();
                replay(cue_counts[pass], std::span(rendered).subspan(pass * restarts * callbacks));
                const auto seconds = std::chrono::steady_clock::now() - begin;
                std::cout << labels[pass]
                          << std::chrono::duration<double, std::milli>(seconds).count() << '\n';
            }
            mono::reset();
            const auto complete = std::chrono::steady_clock::now() - begin_route;
            std::cout << "mono_total_ms " << std::chrono::duration<double, std::milli>(complete).count() << '\n';
            check(payload_reads.load() == cue_counts.size() * restarts, "replay did not validate every input");
            check(std::any_of(rendered.begin(), rendered.begin() + callbacks,
                              [](const Output &out) { return out != Output{}; }), "expected audible fixture");
            std::ofstream witness(argv[3], std::ios::binary);
            witness.write(reinterpret_cast<const char *>(rendered.data()), rendered.size() * sizeof(Output));
            if (retail) {
                auto out = std::span(rendered).first(restarts * callbacks);
                const auto before = payload_reads.load();
                const auto begin = std::chrono::steady_clock::now();
                mono::initialize();
                prefetch(1, 0, true);
                replay(1, out);
                mono::reset();
                const auto time = std::chrono::steady_clock::now() - begin;
                std::cout << "mono_prefetch_ms " << std::chrono::duration<double, std::milli>(time).count() << '\n';
                check(payload_reads.load() == before + 1, "resident cue reread the underlying member");
                witness.write(reinterpret_cast<const char *>(out.data()), out.size_bytes());
            }
            check(bool(witness), "could not record mono witness");
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--replay") {
            audio_root = argv[2];
            mono::initialize();
            const auto play = [] {
                start(1, 0);
                const auto first = wait_for_audio();
                control(0, 1, 0);
                return first;
            };
            const auto original = play();
            check(original != Output{} && play() == original, "replaying changed the PCM");
            // Mutate the first ADX block in place, keeping size, ordinal and mount.
            {
                std::fstream file(audio_root / "SSE/SSE.AFS", std::ios::binary | std::ios::in | std::ios::out);
                file.seekp(2048 + 40 + 2);
                file.put(static_cast<char>(0x53));
                check(bool(file), "cannot change fixture payload");
            }
            const auto changed = play();
            check(changed != original && play() == changed, "replay published stale PCM after a same-sized edit");
            truncate_mount = mount;
            truncate_payload = true;
            const auto reads = payload_reads.load();
            start(1, 0);
            wait_for_reads(reads + 1);
            // The saved game state remains queued until a mixer tick consumes
            // the failed result. No scheduling order between readers is assumed.
            state::Writer queued;
            mono::source_state(queued);
            bool retired = false;
            for (unsigned i = 0; i < 3000 && !retired; ++i) {
                check(silent(), "failed member read published cached PCM");
                state::Writer after;
                mono::source_state(after);
                retired = after.out != queued.out;
                if (!retired) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(retired, "failed AFS request remained pending");
            control(0, 1, 0);
            check(play() == changed, "failed replay poisoned the next read");
            // Hold the old mount's read after it gets a private lease.
            // Rebuild playback and its LRU while that worker is outstanding.
            hold_payload = true;
            const auto started = payload_reads.load();
            start(1, 0);
            wait_for_reads(started + 1);
            mono::reset();
            ++mount;
            mono::initialize();
            hold_payload = false;
            hold_payload.notify_all();
            check(silent(), "retired AFS load published after remount");
            check(play() == changed, "remount lost current member bytes");
            prefetch(1, 0, true);
            const auto held_reads = payload_reads.load();
            check(play() == changed, "prefetched cue changed samples");
            {
                std::fstream file(audio_root / "SSE/SSE.AFS", std::ios::binary | std::ios::in | std::ios::out);
                file.seekp(2048 + 40 + 2);
                file.put(static_cast<char>(0x37));
                check(bool(file), "cannot edit prefetched fixture");
            }
            check(play() == changed && payload_reads.load() == held_reads, "prefetched bytes lost their lifetime");
            prefetch(1, 1, true);
            check(play() != changed, "replaced prefetch reused a former owner's PCM");
            mono::reset();
            return 0;
        }
        check(argc >= 4, "expected installed game data, game volume table and lossless pack");
        const std::filesystem::path game_data = argv[1];
        std::string error;
        if (!installed.open(game_data / "disc.at1layout", error)) throw std::runtime_error(error);
        audio_root = game_data / "audio";
        std::array<std::uint8_t, 4 * 1000> gain_table{};
        std::ifstream gains(argv[2], std::ios::binary);
        gains.read(reinterpret_cast<char *>(gain_table.data()), gain_table.size());
        check(bool(gains), "missing retail attenuation table");
        auto sse = member(audio_root / "SSE/SSE.AFS", 0);
        auto voice = member(audio_root / "voice/V1000.AFS", 0);
        std::vector<std::int16_t> pcm;
        check(iop::native_adx::decode_mono(sse, pcm) == 24000 && pcm.size() == 34888 &&
              std::any_of(pcm.begin(), pcm.end(), [](auto value) { return value != 0; }),
              "retail SSE decode lost its sample extent");
        pcm.clear();
        check(iop::native_adx::decode_mono(voice, pcm) == 24000 && pcm.size() == 78282,
              "retail voice decode lost its sample extent");
        voice.resize(voice.size() - 128);
        const auto unaffected = pcm;
        check(!iop::native_adx::decode_mono(voice, pcm) && pcm == unaffected,
              "truncated data partially published decoded PCM");

        mono::initialize();
        start(3, 0);
        auto output = wait_for_audio();
        const auto first_audible = std::find_if(pcm.begin(), pcm.end(), [](auto value) {
            return value < -512 || value > 512;
        });
        check(first_audible != pcm.end(), "retail voice fixture is silent");
        const auto audible_frame = static_cast<std::size_t>(first_audible - pcm.begin()) * 2 + 1;
        const auto batches = audible_frame / batch + 6;
        check(batches * batch < pcm.size() * 2, "retail voice fixture has no audio after its lead-in");
        std::size_t samples_checked = 0;
        bool audible = false;
        for (std::size_t j = 0; j < batches; ++j) {
            for (const auto actual : output) {
                const auto n = samples_checked++;
                const auto i = n ? (n - 1) >> 1 : 0;
                const auto previous = i ? pcm[i - 1] : 0;
                const auto current = pcm[i];
                const auto expected = !n ? 0 : (n & 1u) ? (previous + current) >> 1 : current;
                check(actual == ((expected * 180) >> 8), "CRI mono phase or centered gain changed");
                audible |= actual != 0;
            }
            if (j + 1 < batches) output = next();
        }
        check(audible, "mono PCM fixture never exercised resampling audible data");
        for (int attenuation = 1; attenuation >= -1000; --attenuation) {
            volume(1, 0, attenuation);
            const auto db = static_cast<unsigned>(-std::clamp(attenuation, -999, 0));
            const auto cri = std::min(le32(gain_table.data() + db * 4), 255u);
            // Original CRI_ADXI +0x27e4 multiplies the center table
            // entries, divides to one decimal digit, then rounds it.
            const auto decigain = (std::uint64_t(cri * 180 * 255 * 10) * 0x81018203u) >> 47;
            const auto gain = static_cast<std::int32_t>((decigain + 5) / 10);
            const auto i = (samples_checked - 1) >> 1;
            const auto source = (samples_checked & 1u) ? (pcm[i - 1] + pcm[i]) >> 1 : pcm[i];
            ++samples_checked;
            std::int32_t sample = 0;
            check(emit_mono(&sample, 1) && sample == ((source * gain) >> 8),
                  "native attenuation differs from the original EE/CRI curve");
        }
        volume(1, 0, 0);
        control(1, 3, 0);
        check(silent(), "pause continued consuming voiced frames");
        start(1, 0);
        wait_for_audio();
        control(2, 3, 0);
        ps2::state::Writer snapshot;
        mono::source_state(snapshot);
        const auto both = next();
        ps2::state::Reader restore(snapshot.out.data(), snapshot.out.size());
        mono::source_state(restore);
        check(next() == both, "checkpoint did not restore both clip phases");

        control(1, 3, 0);
        const auto effects = next();
        ps2::state::Reader restore_again(snapshot.out.data(), snapshot.out.size());
        mono::source_state(restore_again);
        next();
        control(1, 1, 0);
        const auto voiced = next();
        ps2::state::Reader restore_sum(snapshot.out.data(), snapshot.out.size());
        mono::source_state(restore_sum);
        next();
        auto sum = voiced;
        for (std::size_t n = 0; n < sum.size(); ++n) sum[n] += effects[n];
        check(next() == sum, "retail voice and SSE overlap used the wrong channels");

        ps2::state::Reader restore_gain(snapshot.out.data(), snapshot.out.size());
        mono::source_state(restore_gain);
        volume(0, 0, -999);
        volume(1, 1, -999);
        check(next() == both, "volume changed a different member");
        volume(1, 0, -999);
        check(next() == Output{}, "mono group mute did not cover both matching streams");
        volume(1, UINT32_MAX, 0);
        const auto unmuted = next();
        ps2::state::Reader restore_unmuted(snapshot.out.data(), snapshot.out.size());
        mono::source_state(restore_unmuted);
        next();
        next();
        check(next() == unmuted, "volume change rewound a live clip");

        mono::reset();
        mono::initialize();
        start(3, 0);
        wait_for_audio();
        mono::heartbeat();
        start(1, 0);
        control(1, 1, 0);
        start(3, 1);
        control(0, 3, 1);
        check(silent(), "new cue failed to replace the oldest held slot");
        mono::reset();
        check(!provider, "audio reset kept an active mixer callback");
        ++mount;
        mono::initialize();
        const auto reads_before = payload_reads.load();
        truncate_mount = mount;
        truncate_payload = true;
        start(1, 0);
        wait_for_reads(reads_before + 1);
        for (unsigned i = 0; i < 10; ++i) {
            check(silent(), "short read published partial native audio");
            mono::heartbeat();
        }
        start(1, 0);
        wait_for_audio();
        Output samples{};
        std::size_t full_batches = 1;
        while (emit_mono(samples.data(), samples.size())) {
            samples.fill(0);
            ++full_batches;
        }
        check(full_batches == (34888 * 2 + 1 + batch - 1) / batch,
              "completion was not on the 48 kHz game clock");
        mono::heartbeat();
        check(silent(), "completed clip retained audible payload");

        const auto fractional_voice = member(audio_root / "voice/V9000.AFS", 616);
        check(iop::native_adx::decode_mono(fractional_voice, pcm) == 44100 && pcm.size() == 75520,
              "retail 44.1 kHz voice could not be decoded");
        start(11, 616);
        output = wait_for_audio();
        // The retail general resampler's discrete carry and consumed counts.
        constexpr unsigned step = 30105, one = 32768;
        unsigned fraction = 0;
        std::size_t input = 0, output_batches = 0;
        std::int32_t carried = 0;
        audible = false;
        do {
            for (const auto actual : output) {
                std::int32_t expected = 0;
                if (input < pcm.size()) {
                    expected = carried + ((pcm[input] - carried) * static_cast<int>(fraction) >> 15);
                    fraction += step;
                    if (fraction >= one) {
                        fraction -= one;
                        carried = pcm[input++];
                    }
                }
                check(actual == (expected * 180 >> 8), "retail fractional voice phase changed");
                audible |= actual != 0;
            }
            ++output_batches;
            output.fill(0);
        } while (emit_mono(output.data(), output.size()));
        check(audible && input == pcm.size() &&
              output_batches == (pcm.size() * one + step * batch - 1) / (step * batch),
              "retail fractional voice did not reach its completion");
        ++mount;
        check(silent(), "closed mount still contributed PCM");
        mono::reset();

        mono::initialize();
        const auto initial_reads = payload_reads.load();
        struct ReleaseRead {
            ~ReleaseRead() { release(); }
            void release() {
                hold_payload = false;
                hold_payload.notify_all();
            }
        } release;
        hold_payload = true;
        start(3, 0);
        wait_for_reads(initial_reads + 1);
        start(3, 1);
        wait_for_reads(initial_reads + 2); // both independently owned reads are in flight
        mono::reset();
        ++mount;
        mono::initialize();
        start(1, 0);
        release.release();
        wait_for_audio();
        check(payload_reads.load() == initial_reads + 3, "reset reopened a canceled cue");
        mono::reset();
        check_music({argv + 3, static_cast<std::size_t>(argc - 3)});
        check_retail_starts();
        std::cout << "native mono AFS overlap, pause, clock completion, checkpoint, short read, and reset PASS\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
