// Reuse upstream signal/FFT/oracle helpers without copying the production DSP.
#define main upstream_stretch_main
#include "stretch_test.cpp"
#undef main

#include "at1_audio_codec.hpp"
#include <array>
#include <fstream>

Frames polar_tone(std::size_t frames, double side_gain) {
    Frames x(frames * 2);
    for (std::size_t n = 0; n < frames; ++n) {
        x[n * 2] = static_cast<std::int16_t>(std::lrint(9000 * std::sin(2 * M_PI * 440 * n / kRate)));
        x[n * 2 + 1] = static_cast<std::int16_t>(std::lrint(side_gain * x[n * 2]));
    }
    return x;
}
Frames pipe_signal(bool side) {
    SoundPipe pipe;
    Frames out, block(512 * 2);
    std::size_t input = 0;
    double callback = 0;
    // A deterministic 2x-slow producer, emitting real 32-frame SPU batches.
    for (int frame = 0; frame < 300; ++frame) {
        const double now = frame / 30.0;
        while (callback <= now) {
            pipe.render(block.data(), 512, callback);
            out.insert(out.end(), block.begin(), block.end());
            callback += 512.0 / kRate;
        }
        Frames samples(32*2);
        for (int batch = 0; batch < 25; ++batch) {
            for (std::size_t n = 0; n < 32; ++n, ++input) {
                const auto v = static_cast<std::int16_t>(std::lrint(9000 * std::sin(2 * M_PI * 440 * input / kRate)));
                samples[n * 2] = v; samples[n * 2 + 1] = side ? -v : v;
            }
            pipe.push(samples.data(), 32, now);
        }
        pipe.frame(now);
    }
    check(pipe.stats().stretched > 48000 * 5, "full SoundPipe actually exercised stretching, not the identity bypass");
    check(pipe.stats().dry == 0 && pipe.stats().dropped == 0, "synthetic slow-producer witness has neither starvation nor drops");
    return out;
}

namespace {
void test_search_edge() {
    // At tempo 0.2 the third hop sees 212 coarse positions, from 0 to
    // floor(2 * 512 * 0.2) + 640 = 844. Plant the only exact match at the
    // last position, in a partial batch. Its reference starts at 1024.
    constexpr int hop = Stretcher::kHop, edge = 844, reference = 2 * hop;
    auto input = noise(4 * hop, 819);
    for (int i = 0; i < hop * 2; ++i) input[reference * 2 + i] = input[edge * 2 + i];
    Stretcher s;
    Frames out(3 * hop * 2);
    check(s.push(input.data(), 4 * hop) == 4 * hop && s.pull(out.data(), 3 * hop, 0.2) == 3 * hop &&
          std::equal(out.begin(), out.end(), input.begin()),
          "the final search candidate preserves an exactly matching stereo hop");
    check(s.pull(out.data(), 1, 1.0) == 1 && s.position() == edge + hop + 1,
          "unity playback continues from the winning edge candidate");
}

void test_source_reset_tempo() {
    // At a state load only the new timeline may steer the output speed.
    // Precede the same 60 Hz producer with two different game speeds, then
    // restart at the same callback phase, with the same samples and jitter.
    for (unsigned block : {256, 512, 1024, 2048}) {
        const auto replay = [&](unsigned old_hz) {
            Sim sim({}, block);
            for (int i = 0; i < 60; ++i) sim.run_frame(1.0 / old_hz);
            Frames old;
            sim.pipe.heard_tap.take(old);
            sim.pipe.flush();
            const auto before = sim.pipe.stats();
            sim.t = sim.next_block = 2.5;
            for (int i = 0; i < 30; ++i) sim.run_frame(1.0 / 60);
            const auto after = sim.pipe.stats();
            check(after.played > before.played && after.dry == before.dry,
                  "loaded PCM plays without starvation");
            return sim.finish().heard;
        };
        check(replay(30) == replay(60), "loaded PCM is independent of the abandoned source speed");
    }
}

void test_output_gain() {
    PipeConfig config;
    config.stretch = false;
    SoundPipe pipe(config);
    Frames pcm(1024 * 2), out(pcm.size());
    // Include both signs of exact half-way values and full-scale endpoints.
    constexpr std::int16_t values[] = {-32768, 32767, -150, 150, -1, 1, -50, 50};
    for (std::size_t i = 0; i < pcm.size(); ++i) pcm[i] = values[i % std::size(values)];
    constexpr int frames = 240;
    int focus = frames, gain = 100 * frames;
    double now = 0;
    for (const auto &[volume, muted] : {std::pair{37, false}, {50, true}, {99, false}, {0, false}, {100, false}}) {
        pipe.request_volume(volume);
        pipe.request_muted(muted);
        bool exact = true;
        for (std::size_t count : {37, 89, 1024, 1024}) {
            pipe.push(pcm.data(), count, now);
            pipe.render(out.data(), count, now);
            for (std::size_t i = 0; i < count; ++i) {
                if (muted && focus) --focus;
                if (!muted && focus < frames) ++focus;
                if (gain < volume * frames) gain = std::min(gain + 100, volume * frames);
                if (gain > volume * frames) gain = std::max(gain - 100, volume * frames);
                for (unsigned ch = 0; ch < 2; ++ch) {
                    const auto sample = i * 2 + ch;
                    const double scale = double(pcm[sample]) * gain * focus / (100 * frames * frames);
                    exact &= out[sample] == std::lround(scale);
                }
            }
            now += double(count) / kRate;
        }
        check(exact, "stereo gain matches the full ramp and nearest-integer rounding across split callbacks");
    }
}

void test_short_queue_keeps_playing() {
    SoundPipe pipe;
    constexpr std::size_t block = 1024, initial = 3100, burst = 32;
    const auto pcm = polar_tone(initial + burst, -1);
    Frames output(block * 2);
    pipe.push(pcm.data(), initial, 0.0);
    pipe.frame(0.0);
    pipe.render(output.data(), block, 0.0);
    pipe.render(output.data(), block, 0.02);

    // A completed slow tick lowers the requested tempo while the queue holds
    // only one plain device block. A new WSOLA search cannot fill that block.
    pipe.push(pcm.data() + initial * 2, burst, 0.04);
    pipe.frame(0.04);
    pipe.render(output.data(), block, 0.04);
    check(std::equal(output.begin(), output.end(), pcm.begin() + 4 * block),
          "adaptive output plays available stereo PCM when starting WSOLA would underrun");
    check(pipe.stats().played == 3 * block && pipe.stats().dry == 0,
          "low-reserve handoff fills the callback without registering an underrun");
}

void test_stretch_tail_on_hold() {
    constexpr std::size_t initial = 3840;
    const Frames old(initial * 2, 12000), fresh(initial * 2, -12000);
    for (std::size_t block : {256, 512, 1024}) for (bool held : {false, true}) {
        SoundPipe pipe;
        Frames out(block * 2);
        for (std::size_t i = 0; i < initial; i += 32) pipe.push(old.data() + i * 2, 32, 0.0);
        pipe.frame(0.0);
        const double resume = held ? 1.0 : 0.2;
        for (std::size_t i = 0; double(i) / kRate < resume; i += block)
            pipe.render(out.data(), block, double(i) / kRate);
        check(pipe.stats().stretched > 0 && pipe.stats().dry == 1,
              "producer pause crosses an active stretch and a single real underrun");

        pipe.push(fresh.data(), initial, resume);
        pipe.frame(resume);
        pipe.render(out.data(), block, resume);
        if (held)
            check(*std::max_element(out.begin(), out.end()) < 0,
                  "after a long silent hold playback resumes with fresh PCM only");
        else
            check(out.front() > 0, "an ordinary gap keeps the remaining WSOLA history");
    }
}

constexpr std::size_t kHistoryFrames = 640, kFreshFrames = 3200, kWitnessFrames = 1536;
enum class Restart { flush, reopen, adaptive };

Frames render_after_restart(const Frames &old, const Frames &fresh, Restart reason, std::size_t block) {
    PipeConfig config;
    config.stretch = reason != Restart::adaptive;
    SoundPipe pipe(config);
    pipe.push(old.data(), kHistoryFrames, 0.0);
    pipe.frame(0.0);
    switch (reason) {
    case Restart::flush: pipe.flush(); break;
    case Restart::reopen: pipe.device_discontinuity(); break;
    case Restart::adaptive: pipe.request_adaptive(true); break;
    }
    Frames discarded(block * 2, 1);
    pipe.render(discarded.data(), block, 0.01);
    check(std::all_of(discarded.begin(), discarded.end(), [](auto v) { return v == 0; }),
          "restart callback does not directly play the abandoned queue");

    // A recent 150 ms producer gap makes the real controller ask for tempo 0.2.
    // Use the same 32-frame producer batches as the SPU2 sink.
    // Keep that gap on the new timeline instead of timing across a load.
    pipe.push(fresh.data(), 32, 0.01);
    pipe.frame(0.01);
    for (std::size_t i = 32; i < kFreshFrames; i += 32) pipe.push(&fresh[i * 2], 32, 0.16);
    pipe.frame(0.16);
    Frames out(kWitnessFrames * 2);
    for (std::size_t i = 0; i < kWitnessFrames; i += block)
        pipe.render(&out[i * 2], std::min(block, kWitnessFrames - i), 0.161 + double(i) / kRate);
    const auto stats = pipe.stats();
    check(stats.stretched == kWitnessFrames && stats.slowest == 0.2 && !stats.dry && !stats.dropped,
          "restart witness plays every frame through adaptive stretch, without drops or starvation");
    return out;
}

void check_history(const char *label, const Frames &a, const Frames &b) {
    std::size_t different_frames = 0;
    int peak_delta = 0;
    for (std::size_t i = 0; i < a.size(); i += 2) {
        const int delta = std::max(std::abs(int(a[i]) - b[i]), std::abs(int(a[i + 1]) - b[i + 1]));
        different_frames += delta != 0;
        peak_delta = std::max(peak_delta, delta);
    }
    std::printf("%s: %zu/%zu stereo frames differ, peak delta=%d PCM16 counts\n", label, different_frames, a.size() / 2, peak_delta);
    check(different_frames == 0, "new playback is independent of abandoned PCM");
}

Frames history_with_match(const Frames &fresh) {
    Frames old(kHistoryFrames * 2);
    // The second WSOLA hop's reference starts at fresh[512]. Its old search
    // window begins at absolute frame 102 (640 + floor(512*.2) - 640).
    // Plant a best match on the old coarse grid at frame 126, wholly discarded.
    std::copy_n(&fresh[Stretcher::kHop * 2], Stretcher::kHop * 2, &old[126 * 2]);
    return old;
}

void test_restart_history(const char *source, const Frames &fresh) {
    std::printf("adaptive restart PCM: %s\n", source);
    const Frames silence(kHistoryFrames * 2), old = history_with_match(fresh);
    for (const auto &[reason, label] : {std::pair{Restart::flush, "flush"},
                                       std::pair{Restart::reopen, "device reopen"},
                                       std::pair{Restart::adaptive, "direct to adaptive"}}) {
        const auto control = render_after_restart(silence, fresh, reason, 512);
        check_history(label, render_after_restart(old, fresh, reason, 512), control);
        check_history("split callback", render_after_restart(old, fresh, reason, 256), control);
    }

    // Without an explicit flush, entering stretch from unity must also respect
    // the ring's discard boundary: plain copy has already released these frames.
    const auto render_after_copy = [&](const Frames &past) {
        Stretcher s;
        Frames copied(past.size()), out(kWitnessFrames * 2);
        check(s.push(past.data(), kHistoryFrames) == kHistoryFrames &&
              s.pull(copied.data(), kHistoryFrames, 1.0) == kHistoryFrames && copied == past,
              "preceding unity playback copies each frame exactly");
        check(s.push(fresh.data(), kFreshFrames) == kFreshFrames &&
              s.pull(out.data(), kWitnessFrames, 0.2) == kWitnessFrames,
              "stretcher emits the complete window after unity playback");
        return out;
    };
    check_history("unity to stretch", render_after_copy(old), render_after_copy(silence));
}

// Private input: original v4 48 kHz stereo header histories followed by the
// bounded compressed prefix, as extracted by test_audio_cpu.py. The retail
// codec arithmetic is the same kernel used by the in-game native ADX adapter.
bool read_retail_pcm(const char *path, Frames &out) {
    using namespace at1::audio::adx;
    std::ifstream in(path, std::ios::binary);
    std::array<std::uint8_t, 8> seeds;
    if (!in.read(reinterpret_cast<char *>(seeds.data()), seeds.size())) return false;
    const auto seed = [&](std::size_t i) { return std::int16_t((unsigned(seeds[i]) << 8) | seeds[i + 1]); };
    History histories[2] = {{seed(0), seed(2)}, {seed(4), seed(6)}};
    constexpr std::size_t first = 8192;
    out.resize(kFreshFrames * 2);
    for (std::size_t frame = 0; frame < first + kFreshFrames; frame += 32) {
        for (std::size_t ch = 0; ch < 2; ++ch) {
            std::array<std::uint8_t,18> enc;
            if (!in.read(reinterpret_cast<char *>(enc.data()), enc.size())) return false;
            const auto h = Header::read(std::span<const std::uint8_t,2>(enc.data(), 2), 0, 0, 0);
            if (h.end) return false;
            std::array<std::int16_t,32> pcm;
            histories[ch] = decode_block_into(std::span<const std::uint8_t,16>(enc.data() + 2, 16), h.scale,
                                              {7400, -3342}, histories[ch], pcm);
            if (frame >= first)
                for (std::size_t i = 0; i < 32; ++i) out[(frame - first + i) * 2 + ch] = pcm[i];
        }
    }
    return in.peek() == std::char_traits<char>::eof() && rms(out, 0, kFreshFrames) > 100;
}
}

int main(int argc, char **argv) {
    if (argc > 1 && std::string(argv[1]) == "--upstream") return upstream_stretch_main(1, argv);
    if (argc == 3 && std::string(argv[1]) == "--retail-transition") {
        Frames real;
        if (!read_retail_pcm(argv[2], real)) {
            std::fprintf(stderr, "invalid, short or silent retail PCM witness\n");
            return 1;
        }
        test_restart_history("retail STREAM.AFS excerpt", real);
        return g_failed ? 1 : 0;
    }
    test_search_edge();
    test_output_gain();
    test_short_queue_keeps_playing();
    test_stretch_tail_on_hold();
    test_restart_history("deterministic stereo control", noise(kFreshFrames, 773));
    const Frames mid = polar_tone(48000 * 3, 1), side = polar_tone(48000 * 3, -1);
    for (double tempo : {1.0, 0.75, 0.5, 0.2}) {
        const Run a = run_stretcher(mid, tempo), b = run_stretcher(side, tempo, 509);
        // Different callback partitions must not alter the correlation or the
        // stereo polarity rule. A side-only signal is not digital silence.
        bool same = a.out.size() == b.out.size();
        int error = 0, polarity = 0;
        for (std::size_t n = 0; n < std::min(a.out.size(), b.out.size()) / 2; ++n) {
            error = std::max(error, std::abs(int(a.out[n * 2]) - b.out[n * 2]));
            polarity = std::max(polarity, std::abs(int(b.out[n * 2]) + b.out[n * 2 + 1]));
        }
        same = same && error == 0;
        const double frequency = dominant_hz(b.out, 2048);
        const double gain = rms(b.out, 2048, b.out.size() / 2 - 4096) / rms(side, 0, side.size() / 2);
        std::printf("side-only tempo=%.2f mismatch=%d gain=%.5f frequency=%.3f\n", tempo, error, gain, frequency);
        check(same, "polarity-inverting only R leaves L timing and PCM identical, including split-hop callbacks");
        check(polarity <= 1, "the linked stereo output preserves anti-phase relation");
        check(std::abs(frequency - 440) < 2.2, "side-only pitch is unchanged within 0.5 percent");
        check(gain > 0.95 && gain < 1.05, "side-only loudness stays within five percent");
    }
    test_source_reset_tempo();
    const Frames a = pipe_signal(false), b = pipe_signal(true);
    bool same = a.size() == b.size();
    for (std::size_t n = 0; n < std::min(a.size(), b.size()) / 2; ++n) same = same && a[n * 2] == b[n * 2];
    check(same, "real SoundPipe render/controller preserves the stereo-polarity invariant");
    // Near cancellation too: not just the exact-zero mid edge case.
    for (double gain : {-0.999, -0.95, 0.0}) {
        const Frames x = polar_tone(48000 * 3, gain);
        test_ratio("near-side / one-channel tone", x, 2);
    }
    std::printf("stereo DSP: %d/%d passed\n", g_checked - g_failed, g_checked);
    return g_failed ? 1 : 0;
}
