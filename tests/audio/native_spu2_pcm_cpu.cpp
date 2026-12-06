#include "iop/spu2.cpp"
#include <array>

namespace fixture {
unsigned checks{}, failed{};
void check(bool ok, const char *name) {
    ++checks;
    if (!ok) { ++failed; std::printf("FAIL %s\n", name); }
}
}
namespace ps2::iop {
std::uint8_t g_ram[kRamSize + 16]{};
void bad_span(const char *, std::uint32_t, std::uint64_t, const char *) {}
}
namespace ps2::iop::hw {
void dma_progress(unsigned, std::uint32_t) {} void raise_interrupt(unsigned) {} }
namespace ps2::iop::kernel {
std::uint64_t now() { return 0; }
void register_job(std::uint32_t, JobHandler) {}
void schedule(std::uint64_t, const Job &) {}
}
namespace {
namespace spu = ps2::iop::spu2;
void host_spans() {
    std::uint8_t left[550], right[550];
    for (unsigned i = 0; i < 550; ++i) { left[i] = std::uint8_t(i * 27 + 193); right[i] = std::uint8_t(i * 19 + 67); }
    for (unsigned offset = 0; offset < 16; ++offset) {
        for (unsigned frames : {0u, 1u, 7u, 8u, 9u, 31u, 255u, 256u, 257u}) {
            std::int16_t output[260][2];
            for (auto &sample : output) sample[0] = sample[1] = 1234;
            ps2::audio::native_pcm::interleave(left + offset, right + 15 - offset, frames, output);
            bool equal = true;
            for (unsigned n = 0; n < 260; ++n) {
                std::int16_t expected[2] = {1234, 1234};
                if (n < frames) {
                    std::memcpy(&expected[0], left + offset + n * 2, 2);
                    std::memcpy(&expected[1], right + 15 - offset + n * 2, 2);
                }
                equal &= output[n][0] == expected[0] && output[n][1] == expected[1];
            }
            fixture::check(equal, "native planar conversion preserves all bits, unaligned sources and untouched tail");
        }
    }
}
void noise_resume() {
    // Run a core with no noise consumer alongside an audible reference, then
    // enable a consumer after arbitrary clock changes and compare every sample.
    spu::Core audible, quiet;
    constexpr auto level = spu::kNoiseLevel >> 1, timer = spu::kNoiseTimer >> 1;
    std::int16_t expected[spu::kBatch], resumed[spu::kBatch];
    bool exact = true;
    for (unsigned clock = 0; clock < 64; ++clock) {
        const int reload = 0x20000 >> (clock >> 2);
        for (int initial : {-3 * reload, -1, 0, 1, 128, 224, reload - 1, reload, reload + 1}) {
            quiet.regs[level] = audible.regs[level] = 0x8631;
            quiet.regs[timer] = audible.regs[timer] = static_cast<std::uint16_t>(initial);
            quiet.regs[timer + 1] = audible.regs[timer + 1] = static_cast<std::uint32_t>(initial) >> 16;
            for (unsigned batch = 0; batch < 17; ++batch) {
                quiet.attr = audible.attr = static_cast<std::uint16_t>(((clock + batch / 3) % 64) << 8);
                spu::run_noise(audible, expected);
                const bool listen = (batch % 3) == 2;
                spu::run_noise(quiet, listen ? resumed : nullptr);
                exact &= std::equal(audible.regs + level, audible.regs + timer + 2, quiet.regs + level);
                if (listen) exact &= std::equal(std::begin(expected), std::end(expected), resumed);
            }
        }
    }
    fixture::check(exact, "silent noise clocks preserve every register and resume with identical PCM at every rate");
}

void refill(unsigned id) {
    spu::reset();
    constexpr unsigned reads[] = {0, 1, 255, 257, 509};
    constexpr unsigned counts[] = {0, 1, 63, 256};
    constexpr unsigned lengths[] = {1, 7, 8, 31, 255, 256};
    const unsigned core = id & 1;
    auto &k = spu::g_cores[core];
    k.input_read = reads[(id / 2) % 5]; k.input_count = counts[(id / 10) % 4];
    const auto old_count = k.input_count;
    const auto frames = lengths[(id / 7) % 6];
    const unsigned address = id & 4 ? ps2::iop::kRamSize - 1 - id % 11 : 0x10001 + id % 16;
    for (unsigned n = 0; n < spu::kInputFrames; ++n) {
        k.input[n][0] = std::int16_t(n * 97); k.input[n][1] = std::int16_t(n * 193);
        spu::ram()[spu::kInputBase[core] + n] = 0xd17e;
        spu::ram()[spu::kInputBase[core] + 512 + n] = 0xb93f;
    }
    const auto before = k;
    std::array<std::array<std::int16_t, 2>, 512> expected{};
    std::array<std::uint16_t, 1024> expected_ram{};
    for (unsigned i = 0; i < 512; ++i) expected[i] = {k.input[i][0], k.input[i][1]};
    std::copy_n(spu::ram() + spu::kInputBase[core], 1024, expected_ram.begin());
    for (unsigned n = 0; n < frames; ++n) {
        const unsigned slot = (k.input_read + k.input_count + n) % 512;
        for (unsigned channel = 0; channel < 2; ++channel) {
            std::uint8_t bytes[2];
            for (unsigned byte = 0; byte < 2; ++byte)
                bytes[byte] = *ps2::iop::ram_ptr(address + channel * frames * 2 + n * 2 + byte);
            std::memcpy(&expected[slot][channel], bytes, 2);
            std::memcpy(&expected_ram[channel * 512 + slot], bytes, 2);
        }
    }
    k.transfers.push_back({0x80000000u | address, frames * 4, -1});
    spu::feed_input(core);
    bool equal = true;
    for (unsigned n = 0; n < 512; ++n) equal &= k.input[n][0] == expected[n][0] && k.input[n][1] == expected[n][1];
    fixture::check(equal, "actual ADMA refill publishes exact stereo PCM across ring boundaries");
    fixture::check(std::equal(expected_ram.begin(), expected_ram.end(), spu::ram() + spu::kInputBase[core]),
                   "compatibility planar RAM receives only the owned samples");
    fixture::check(k.input_read == before.input_read && k.input_count == old_count + frames && k.transfers.empty(),
                   "refill preserves cursor and atomically publishes count/completion ownership");
}
}
int main() {
    for (unsigned i = 0; i < ps2::iop::kRamSize; ++i) ps2::iop::g_ram[i] = std::uint8_t(i * 53 + (i >> 7));
    host_spans();
    noise_resume();
    for (unsigned id = 0; id < 120; ++id) refill(id);
    std::printf("native PCM refill contract: %u/%u passed\n", fixture::checks - fixture::failed, fixture::checks);
    return fixture::failed ? 1 : 0;
}

