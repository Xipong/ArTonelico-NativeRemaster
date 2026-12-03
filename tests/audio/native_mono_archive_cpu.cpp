#include "at1_mono_audio.hpp"
#include "native_adx.hpp"
#include "ps2/disc.hpp"
#include "ps2/generated.hpp"
#include "ps2/state.hpp"
#include "spu2.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {
using namespace ps2;
namespace mono = at1_mono_audio;
constexpr std::uint32_t done = 0x00149620;
constexpr std::size_t batch = 48;
using Output = std::array<std::int32_t, batch>;
std::filesystem::path audio_root;
std::atomic<unsigned> payload_reads{};
std::atomic<bool> truncate_payload{};
std::uint64_t mount{1};
iop::spu2::NativeMonoInput provider{};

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

Output next() {
    Output answer{};
    check(provider && provider(answer.data(), answer.size()), "no active PCM output");
    return answer;
}

bool silent() {
    Output answer{};
    return !provider || !provider(answer.data(), answer.size());
}

void wait_for_reads(unsigned count) {
    for (unsigned attempt = 0; attempt < 3000 && payload_reads.load() < count; ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    check(payload_reads.load() >= count, "reader failed to select the indexed archive member");
}

Output wait_for_audio() {
    for (unsigned attempt = 0; attempt < 3000; ++attempt) {
        Output answer{};
        if (provider && provider(answer.data(), answer.size())) return answer;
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
}

namespace ps2 {
void iop::spu2::set_native_mono_input(NativeMonoInput callback) { provider = callback; }
std::uint64_t disc::mount_revision() { return ::mount; }
bool disc::native_read_current(std::uint64_t this_mount) { return this_mount == ::mount; }
disc::NativeFile disc::open_native_file(const std::string &name) {
    std::filesystem::path relative = name;
    if (name.starts_with("VPACK/")) relative = std::filesystem::path("voice") / relative.filename();
    else relative = relative.lexically_relative("SOUND");
    const auto path = audio_root / relative;
    auto file = std::make_shared<std::ifstream>(path, std::ios::binary);
    if (!*file) return {};
    return {::mount, std::filesystem::file_size(path), [file](std::uint64_t offset, void *memory, std::size_t bytes) {
        file->clear();
        file->seekg(offset);
        file->read(static_cast<char *>(memory), bytes);
        if (offset > 0) {
            ++payload_reads;
            if (truncate_payload.exchange(false)) throw std::runtime_error("short installed ADX read");
        }
        if (!*file) throw std::runtime_error("short fixture component read");
    }};
}
}

int main(int argc, char **argv) {
    try {
        check(argc == 2, "expected installed audio tree");
        audio_root = argv[1];
        auto sse = member(audio_root / "SSE/SSE.AFS", 0);
        auto voice = member(audio_root / "voice/V1000.AFS", 0);
        std::vector<std::int16_t> pcm;
        check(iop::native_adx::decode_mono24(sse, pcm) && pcm.size() == 34888 &&
              std::any_of(pcm.begin(), pcm.end(), [](auto value) { return value != 0; }),
              "retail SSE decode lost its sample extent");
        pcm.clear();
        check(iop::native_adx::decode_mono24(voice, pcm) && pcm.size() == 78282,
              "retail voice decode lost its sample extent");
        voice.resize(voice.size() - 128);
        const auto unaffected = pcm;
        check(!iop::native_adx::decode_mono24(voice, pcm) && pcm == unaffected,
              "truncated data partially published decoded PCM");

        mono::initialize();
        auto music = request(0, 0);
        check(!mono::start(music) && music.pc != done, "archive 0 belongs to music");
        start(3, 0);
        wait_for_audio();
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

        mono::reset();
        check(!provider, "audio reset kept an active mixer callback");
        mono::initialize();
        const auto reads_before = payload_reads.load();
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
        while (provider(samples.data(), samples.size())) {
            samples.fill(0);
            ++full_batches;
        }
        check(full_batches == (34888 * 2 + batch - 1) / batch, "completion was not on the 48 kHz game clock");
        mono::heartbeat();
        check(silent(), "completed clip retained audible payload");
        ++mount;
        check(silent(), "closed mount still contributed PCM");
        mono::reset();
        std::cout << "native mono AFS overlap, pause, clock completion, checkpoint, short read, and reset PASS\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
