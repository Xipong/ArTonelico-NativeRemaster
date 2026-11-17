// CPU-only production consumer: register -> Sony ADPCM -> voice -> tick -> PCM.
// Independent analytic coefficient oracle: Near's public-domain SPU generator,
// credit nocash/Ryphecha, https://forums.nesdev.org/viewtopic.php?t=10586&start=30
// Its 1024 polyphase coefficients are checked against pinned PCSX2 by the runner.
#include "iop/spu2.hpp"
#include "iop/kernel.hpp"
#include "iop/hw.hpp"
#include "ps2/state.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fixture {
std::uint64_t clock = 0, next = 0;
ps2::iop::kernel::JobHandler handler = nullptr;
std::vector<std::int16_t> pcm;
int checks = 0, failed = 0;
void check(bool ok, const char *name) {
    ++checks;
    if (!ok) ++failed;
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
}
void advance(unsigned batches = 1) {
    while (batches--) {
        clock = next;
        handler(ps2::iop::kernel::Job{ps2::iop::kernel::kJobSpuTick});
    }
}
}
namespace ps2::iop {
std::uint8_t g_ram[kRamSize + 16] = {};
void bad_span(const char *, std::uint32_t, std::uint64_t, const char *) { std::abort(); }
}
namespace ps2::iop::hw {
void dma_progress(unsigned, std::uint32_t) {} void raise_interrupt(unsigned) {} }
namespace ps2::iop::kernel {
std::uint64_t now() { return fixture::clock; }
void register_job(std::uint32_t kind, JobHandler h) {
    if (kind == kJobSpuTick) fixture::handler = h;
}
void schedule(std::uint64_t at, const Job &job) {
    if (job.kind == kJobSpuTick) fixture::next = at;
}
}
namespace {
namespace spu = ps2::iop::spu2;
using Coefficients = std::array<std::array<int, 4>, 256>;
Coefficients coefficients() {
    // Generate numerically, not by reading production's table or helper.
    constexpr double pi = 3.1415926535897932384626433832795;
    std::array<double, 512> kernel{};
    double sum = 0;
    for (unsigned n = 0; n != 512; ++n) {
        const double x = n + 0.5;
        const double window = 1 + (std::cos(pi * x * 2 / 1023) - 1) / 2
                                + (std::cos(pi * x * 4 / 1023) - 1) * 0.08;
        kernel[511 - n] = std::sin(pi * x * 2.048 / 1024) / x * window;
        sum += kernel[511 - n];
    }
    for (double &x : kernel) x *= 32640.0 * 128 / sum;
    Coefficients out{};
    for (unsigned phase = 0; phase != 256; ++phase) {
        const unsigned at[] = {255 - phase, 511 - phase, 256 + phase, phase};
        double error = -32640;
        for (unsigned i : at) error += kernel[i];
        for (unsigned tap = 0; tap != 4; ++tap)
            out[phase][tap] = static_cast<int>(std::nearbyint(kernel[at[tap]] - error / 4));
    }
    return out;
}
const auto gaussian = coefficients();
void reg(unsigned off, unsigned value) { spu::write(0x1f900000u + off, value, 2); }
void reset() {
    fixture::clock = fixture::next = 0;
    fixture::pcm.clear();
    spu::reset();
    spu::set_sink([](const std::int16_t *lr, std::size_t frames) {
        fixture::pcm.insert(fixture::pcm.end(), lr, lr + frames * 2);
    });
}
struct Block { std::uint16_t header; std::array<std::uint16_t, 7> words; };
std::array<Block, 4> bank(bool impulse = false) {
    std::array<Block, 4> b{};
    for (unsigned j = 0; j != 4; ++j) {
        // Intro then a three-block loop; multiple predictors and signed samples.
        const unsigned filter[] = {0, 2, 1, 4};
        const unsigned flags[] = {0, 4, 0, 3};
        b[j].header = static_cast<std::uint16_t>((flags[j] << 8) | (filter[j] << 4) | (5 + j));
        for (unsigned n = 0; n != 28; ++n) {
            unsigned nibble = ((n * 5 + j * 3) ^ (n >> 1)) & 15;
            if (impulse) nibble = j == 0 && n == 8 ? 7 : 0;
            b[j].words[n / 4] |= static_cast<std::uint16_t>(nibble << ((n % 4) * 4));
        }
        if (impulse) b[j].header &= 0xff00; // filter/shift 0: exactly one impulse
    }
    return b;
}
std::vector<int> decoded(const std::array<Block, 4> &b, unsigned count) {
    const int c[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}};
    int p1 = 0, p2 = 0;
    unsigned block = 0, loop = 0;
    std::vector<int> out;
    while (out.size() < count) {
        const auto &in = b[block];
        const unsigned filter = (in.header >> 4) & 15;
        for (unsigned n = 0; n != 28; ++n) {
            const int nibble = (in.words[n / 4] >> ((n % 4) * 4)) & 15;
            int s = (nibble < 8 ? nibble : nibble - 16) * 4096;
            s >>= in.header & 15;
            s += (p1 * c[filter][0] + p2 * c[filter][1] + 32) >> 6;
            s = std::clamp(s, -32768, 32767);
            out.push_back(s); p2 = p1; p1 = s;
        }
        if (in.header & 0x400) loop = block;
        block = in.header & 0x100 ? loop : block + 1;
    }
    return out;
}
void configure(unsigned pitch, unsigned core = 0, bool impulse = false, bool wet = false) {
    reset();
    const auto b = bank(impulse);
    for (unsigned j = 0; j != b.size(); ++j) {
        auto *dest = spu::ram() + 0x4000 + 8 * j;
        dest[0] = b[j].header;
        std::copy(b[j].words.begin(), b[j].words.end(), dest + 1);
    }
    const unsigned base = core * 0x400;
    reg(base, 0x3fff); reg(base + 2, 0x3fff); reg(base + 4, pitch);
    // Explicit ENVX and slow rates keep the envelope exactly 32767 in this probe.
    reg(base + 6, 0x7fff); reg(base + 8, 0x1fc0);
    reg(base + 0x1c0, 0); reg(base + 0x1c2, 0x4000);
    for (unsigned off : {0x188u, 0x190u, 0x18cu, 0x194u}) reg(base + off, 1);
    if (wet) {
        reg(base + 0x19a, 0x80); reg(base + 0x198, 0x300);
        reg(base + 0x2e0, 0x0e); reg(base + 0x2e2, 0); reg(base + 0x33c, 0x0e);
        reg(0x760 + core * 0x28 + 0x14, 0x7fff);
        reg(0x760 + core * 0x28 + 0x24, 0x8000);
        reg(0x760 + core * 0x28 + 0x26, 0x8000);
    }
    reg(base + 0x1a0, 1); reg(base + 0x0a, 0x7fff);
}
int interpolated(const std::vector<int> &input, std::uint64_t pos) {
    const auto &c = gaussian[(pos & 0xfff) >> 4];
    int result = 0;
    const auto latest = static_cast<std::int64_t>(pos >> 12);
    for (int tap = 0; tap != 4; ++tap) {
        const auto index = latest - 3 + tap;
        const int s = index < 0 ? 0 : input.at(static_cast<std::size_t>(index));
        // Each tap rounds down individually, like the pinned SPU2 reference.
        result += (s * c[tap]) >> 15;
    }
    return result;
}
int output(int s) { return ((((s * 32767) >> 15) * 32766) >> 15) * 32766 >> 15; }
void exact(unsigned pitch, unsigned core, bool impulse = false) {
    configure(pitch, core, impulse);
    const unsigned frames = pitch == 0x1001 ? 8192 : 2048;
    fixture::advance(frames / 32);
    const auto source = decoded(bank(impulse), frames * 4 + 4);
    const unsigned step = std::min(pitch, 0x3fffu);
    unsigned errors = 0, differs_linear = 0;
    int max_error = 0;
    for (unsigned n = 0; n != frames; ++n) {
        const std::uint64_t pos = std::uint64_t(n) * step;
        const int want = output(interpolated(source, pos));
        const unsigned at = static_cast<unsigned>(pos >> 12), frac = pos & 0xfff;
        const int old = output((source[at] * int(4096 - frac) + source[at + 1] * int(frac)) >> 12);
        differs_linear += want != old;
        for (unsigned ch = 0; ch != 2; ++ch) {
            const int error = std::abs(int(fixture::pcm[n * 2 + ch]) - want);
            errors += error != 0; max_error = std::max(max_error, error);
        }
    }
    std::printf("reference pitch=0x%04x core=%u impulse=%u frames=%u mismatches=%u max_error=%d different_from_linear=%u\n",
                pitch, core, impulse, frames, errors, max_error, differs_linear);
    fixture::check(!errors, "PCM matches all causal Gaussian taps through intro, block transitions and loops");
    fixture::check(fixture::pcm.size() == frames * 2 && fixture::next == std::uint64_t(frames + 32) * 768,
                   "original pitch increment and 48 kHz emulated sample clock retained");
}
std::vector<std::uint8_t> save() {
    ps2::state::Writer s; spu::state(s); s.tag("after"); return s.out;
}
void load(const std::vector<std::uint8_t> &data) {
    ps2::state::Reader s(data.data(), data.size()); spu::state(s); s.tag("after");
}
void roundtrip(unsigned pitch, unsigned before) {
    configure(pitch); fixture::advance(before);
    const auto checkpoint = save();
    fixture::pcm.clear(); fixture::advance(8); const auto uninterrupted = fixture::pcm;
    // A cold reset first detects stale/nonserialized interpolation history.
    reset(); load(checkpoint); fixture::pcm.clear(); fixture::advance(8);
    std::printf("roundtrip pitch=0x%04x batches_before=%u samples=%zu state_bytes=%zu\n",
                pitch, before, uninterrupted.size() / 2, checkpoint.size());
    fixture::check(uninterrupted == fixture::pcm, "cold save/load is sample-exact, including loop/block prefix history");
}
void legacy(const char *path) {
    std::ifstream file(path, std::ios::binary);
    const std::vector<std::uint8_t> old{std::istreambuf_iterator<char>(file), {}};
    fixture::check(file.good() || file.eof(), "legacy fixture read");
    reset(); load(old); const auto upgraded = save();
    constexpr std::size_t ram_end = 8 + 4 + (1 << 20) * 2;
    std::uint32_t words = 0; std::memcpy(&words, upgraded.data() + 8, 4);
    std::uint32_t old_words = 0;
    if (old.size() >= 12) std::memcpy(&old_words, old.data() + 8, 4);
    const auto old_extra = old_words >= (1u << 20) ? (old_words - (1u << 20)) * 2u : 0u;
    const auto extra = (words - (1 << 20)) * 2;
    fixture::check((old_words == (1u << 20) || old_words == (1u << 20) + 148) &&
                   words == (1 << 20) + 156 && upgraded.size() + old_extra == old.size() + 312,
                   "explicit spu2g02 vector trailer is exactly 312 bytes; Voice POD and following sections unchanged");
    const bool same_tail = old.size() >= ram_end + old_extra && upgraded.size() >= ram_end + extra &&
        std::equal(old.begin() + ram_end + old_extra, old.end(), upgraded.begin() + ram_end + extra, upgraded.end());
    fixture::check(same_tail, "real pre-change state loads with byte-identical Voice/core/POD tail and next section");
    fixture::advance(4);
    const auto source = decoded(bank(), 600);
    bool exact_after_prefix = true;
    for (unsigned n = 3; n != 128; ++n) {
        const int want = output(interpolated(source, std::uint64_t(224 + n) * 0x1001));
        exact_after_prefix &= fixture::pcm[2 * n] == want && fixture::pcm[2 * n + 1] == want;
    }
    fixture::check(exact_after_prefix, "legacy missing history is deterministic zero prefix, exact after three decoded samples");
    const auto checkpoint = save(); fixture::pcm.clear(); fixture::advance(4); const auto expected = fixture::pcm;
    reset(); load(checkpoint); fixture::pcm.clear(); fixture::advance(4);
    fixture::check(expected == fixture::pcm, "upgraded legacy state resumes sample-exactly");
    if (extra == 312) {
        auto corrupt = upgraded; corrupt[ram_end] ^= 1;
        bool rejected = false;
        try { load(corrupt); } catch (const std::runtime_error &) { rejected = true; }
        fixture::check(rejected, "unknown interpolation state trailer is rejected, not silently misread");
        corrupt = upgraded; corrupt.resize(ram_end + 10); rejected = false;
        try { load(corrupt); } catch (const std::runtime_error &) { rejected = true; }
        fixture::check(rejected, "truncated interpolation history is rejected");
    }
}
void wet_and_rekey() {
    configure(0x1001, 0, false, true); fixture::advance(7);
    // Wet PCM still reaches production reverb input rings (rather than muting effects).
    bool wet_nonzero = false;
    for (unsigned n = 0; n != 32; ++n) wet_nonzero |= spu::ram()[0x1400 + 224 + n] != 0;
    fixture::check(wet_nonzero, "Gaussian voices retain wet routing and active reverb input");
    reg(0x1a0, 1); reg(0x0a, 0x7fff); fixture::pcm.clear(); fixture::advance(1);
    const auto after_rekey = fixture::pcm;
    configure(0x1001, 0, false, true); fixture::advance(1);
    fixture::check(after_rekey == fixture::pcm, "KON clears causal history; re-key does not reuse previous loop samples");
}

void all_voices() {
    configure(0x1001);
    for (unsigned core = 0; core != 2; ++core) {
        const unsigned base = core * 0x400;
        for (unsigned voice = 0; voice != 24; ++voice) {
            const unsigned v = base + voice * 16;
            reg(v, 0x10); reg(v + 2, 0x7ff0); // small L, phase-inverted R, no clipping
            reg(v + 4, 0x1001 + (voice + core * 24) * 37);
            reg(v + 6, 0x7fff); reg(v + 8, 0x1fc0);
            reg(base + 0x1c0 + voice * 12, 0); reg(base + 0x1c2 + voice * 12, 0x4000);
        }
        for (unsigned off : {0x188u, 0x190u}) { reg(base + off, 0xffff); reg(base + off + 2, 0xff); }
        reg(base + 0x1a0, 0xffff); reg(base + 0x1a2, 0xff);
        for (unsigned voice = 0; voice != 24; ++voice) reg(base + voice * 16 + 0xa, 0x7fff);
    }
    fixture::advance(64);
    const auto source = decoded(bank(), 9000);
    bool exact = true;
    for (unsigned n = 0; n != 2048; ++n) {
        int mix[2] = {};
        for (unsigned core = 0; core != 2; ++core) {
            int bus[2] = {};
            for (unsigned voice = 0; voice != 24; ++voice) {
                const auto pos = std::uint64_t(n) * (0x1001 + (voice + core * 24) * 37);
                const int sample = interpolated(source, pos) * 32767 >> 15;
                bus[0] += sample * 32 >> 15; bus[1] += sample * -32 >> 15;
            }
            for (unsigned ch = 0; ch != 2; ++ch) mix[ch] += bus[ch] * 32766 >> 15;
        }
        for (unsigned ch = 0; ch != 2; ++ch) exact &= fixture::pcm[2 * n + ch] == mix[ch];
    }
    fixture::check(exact, "48 independently pitched voices on both cores match Gaussian mixed PCM, signed stereo gains intact");
    const auto checkpoint = save(); fixture::pcm.clear(); fixture::advance(7); const auto expected = fixture::pcm;
    reset(); load(checkpoint); fixture::pcm.clear(); fixture::advance(7);
    fixture::check(expected == fixture::pcm, "all 48 interpolation histories survive cold save/load independently");
}
}
int main(int argc, char **argv) {
    if (argc == 3 && std::string(argv[1]) == "--coefficients") {
        std::ofstream file(argv[2]);
        for (const auto &row : gaussian) for (int c : row) file << c << '\n';
        return file ? 0 : 2;
    }
    if (argc == 3 && std::string(argv[1]) == "--write-state") {
        configure(0x1001); fixture::advance(7); const auto data = save();
        std::ofstream file(argv[2], std::ios::binary);
        file.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
        std::printf("state_bytes=%zu\n", data.size()); return file ? 0 : 2;
    }
    if (argc == 4 && std::string(argv[1]) == "--resave") {
        std::ifstream input(argv[2], std::ios::binary);
        const std::vector<std::uint8_t> data{std::istreambuf_iterator<char>(input), {}};
        reset(); load(data); const auto result = save();
        std::ofstream output_file(argv[3], std::ios::binary);
        output_file.write(reinterpret_cast<const char *>(result.data()), static_cast<std::streamsize>(result.size()));
        return output_file ? 0 : 2;
    }
    unsigned core = 0;
    for (unsigned pitch : {0u, 1u, 0x10u, 0x345u, 0x800u, 0xfffu, 0x1000u, 0x1001u, 0x1800u, 0x237fu, 0x3fffu, 0xffffu})
        exact(pitch, core++ & 1u);
    exact(0x800, 0, true); exact(0x1001, 1, true);
    for (unsigned pitch : {0u, 0x800u, 0x1001u, 0x3fffu})
        for (unsigned batch : {1u, 7u, 14u}) roundtrip(pitch, batch);
    wet_and_rekey();
    all_voices();
    if (argc == 3 && std::string(argv[1]) == "--legacy") legacy(argv[2]);
    std::printf("spu2-quality: %d/%d passed\n", fixture::checks - fixture::failed, fixture::checks);
    return fixture::failed ? 1 : 0;
}

