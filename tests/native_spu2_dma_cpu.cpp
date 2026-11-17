// Production DMA entrypoint against a byte-addressed mirrored-RAM oracle.
#include "iop/spu2.cpp"
#include <array>

namespace fixture {
struct Event { std::uint64_t at; std::uint32_t kind, arg, tsa; std::uint16_t before; };
std::vector<Event> events;
unsigned checks{}, failed{};
unsigned watched_core{}, watched_word{};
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
void dma_progress(unsigned, std::uint32_t) {}
void raise_interrupt(unsigned line) {
    const auto tsa = spu2::g_cores[fixture::watched_core].tsa;
    fixture::events.push_back({1000, 0xffffffffu, line, tsa, spu2::ram()[fixture::watched_word]});
}
}
namespace ps2::iop::kernel {
std::uint64_t now() { return 1000; }
void register_job(std::uint32_t, JobHandler) {}
void schedule(std::uint64_t at, const Job &job) {
    fixture::events.push_back({at, job.kind, job.a, spu2::g_cores[0].tsa, 0});
}
}
namespace {
namespace spu = ps2::iop::spu2;
void transfer(unsigned id, bool to_spu, std::uint32_t words) {
    spu::reset(); fixture::events.clear();
    for (unsigned i = 0; i < ps2::iop::kRamSize; ++i) ps2::iop::g_ram[i] = std::uint8_t(i * 13 + (i >> 8));
    for (unsigned i = 0; i < spu::kRamWords; ++i) spu::ram()[i] = std::uint16_t(i * 29 + (i >> 7) + 0xa643);
    std::fill_n(ps2::iop::g_ram + ps2::iop::kRamSize, 16, 0xd7);
    const std::uint32_t iop_start = id & 1 ? ps2::iop::kRamSize - 1 - id % 5 : 0x1267;
    const std::uint32_t spu_start = id & 2 ? spu::kRamWords - 1 - id % 3 : 0x349a;
    fixture::watched_core = (id / 2) % 2;
    fixture::watched_word = spu_start;
    const auto initial_word = spu::ram()[spu_start];
    auto &core = spu::g_cores[fixture::watched_core];
    core.tsa = spu_start;
    for (auto &irq : spu::g_cores) { irq.attr = 0x40; irq.irqa = (spu_start + (words ? 1 : 0)) & spu::kRamMask; }
    auto expected_iop = std::vector<std::uint8_t>(ps2::iop::g_ram, ps2::iop::g_ram + ps2::iop::kRamSize + 16);
    const auto *spu_bytes = reinterpret_cast<const std::uint8_t *>(spu::ram());
    auto expected_spu = std::vector<std::uint8_t>(spu_bytes, spu_bytes + spu::kRamWords * 2);
    for (std::uint64_t i = 0; i < std::uint64_t(words) * 4; ++i) {
        const unsigned src = (iop_start + i) & (ps2::iop::kRamSize - 1);
        const unsigned dst = (spu_start * 2 + i) & (spu::kRamWords * 2 - 1);
        if (to_spu) expected_spu[dst] = expected_iop[src];
        else expected_iop[src] = expected_spu[dst];
    }
    spu::dma(fixture::watched_core, 0xa0000000u | iop_start, words, to_spu, 4);
    fixture::check(std::equal(expected_spu.begin(), expected_spu.end(), spu_bytes), "native bank transfer matches mirrored SPU byte oracle");
    fixture::check(std::equal(expected_iop.begin(), expected_iop.end(), ps2::iop::g_ram), "IOP data and padding are exact across odd/mirrored endpoints");
    fixture::check(core.tsa == ((spu_start + std::uint64_t(words) * 2) & spu::kRamMask), "TSA advances by the complete transfer");
    const auto irq_count = std::count_if(fixture::events.begin(), fixture::events.end(), [](const auto &e) { return e.kind == 0xffffffffu; });
    fixture::check(irq_count == (to_spu && words ? 2 : 0), "write DMA retains both cores' interrupt ownership; read DMA raises none");
    fixture::check(std::all_of(fixture::events.begin(), fixture::events.end(), [&](const auto &event) {
        return event.kind != 0xffffffffu || (event.tsa == spu_start && event.before == initial_word);
    }), "IRQ observes the original TSA and sample bank before publication");
    const auto &done = fixture::events.back();
    fixture::check(done.kind == ps2::iop::kernel::kJobDmaDone && done.arg == 4 && done.at == 1064 + words / 4,
                   "DMA completion retains its guest-clock boundary");
    fixture::check(fixture::events.front().kind == ps2::iop::kernel::kJobSpuTick &&
                   fixture::events.front().at == 1000 + 32 * 768, "sample clock starts before transfer publication");
}
void empty_adma() {
    spu::reset(); fixture::events.clear();
    spu::g_cores[0].admas = 1;
    spu::dma(0, ps2::iop::kRamSize - 1, 0, true, 4);
    fixture::check(spu::g_cores[0].input_count == 0 && spu::g_cores[0].transfers.empty(),
                   "empty ADMA completes without inventing a stereo frame");
    const auto &done = fixture::events.back();
    fixture::check(done.kind == ps2::iop::kernel::kJobDmaDone && done.arg == 4 && done.at == 1032,
                   "empty ADMA preserves FIFO completion latency");
}
}
int main() {
    unsigned id = 0;
    for (const unsigned words : {0u, 1u, 3u, 257u, 4096u, ps2::iop::kRamSize / 4 + 17})
        for (const bool to_spu : {false, true}) transfer(id++, to_spu, words);
    empty_adma();
    std::printf("native SPU2 DMA contract: %u/%u passed\n", fixture::checks - fixture::failed, fixture::checks);
    return fixture::failed ? 1 : 0;
}

