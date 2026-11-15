// Reuse upstream signal/FFT/oracle helpers without copying the production DSP.
#define main upstream_stretch_main
#include "stretch_test.cpp"
#undef main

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
        Frames samples = polar_tone(32, 1);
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
int main(int argc, char **argv) {
    if (argc > 1 && std::string(argv[1]) == "--upstream") return upstream_stretch_main(1, argv);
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
    const Frames a = pipe_signal(false), b = pipe_signal(true);
    bool same = a.size() == b.size();
    for (std::size_t n = 0; n < std::min(a.size(), b.size()) / 2; ++n) same = same && a[n * 2] == b[n * 2];
    check(same, "real SoundPipe render/controller preserves the stereo-polarity invariant");
    // Near cancellation too: not just the exact-zero mid edge case.
    for (double gain : {-0.999, -0.95, 0.0}) {
        const Frames x = polar_tone(48000 * 3, gain);
        test_ratio("near-side / one-channel tone", x, 440, 2);
    }
    std::printf("stereo DSP: %d/%d passed\n", g_checked - g_failed, g_checked);
    return g_failed ? 1 : 0;
}
