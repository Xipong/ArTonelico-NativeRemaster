// Tiny CPU contract: actual production ADMA mixer versus its retained scalar
// consumer. No device/game. Including the TU also admits deliberately short and
// unaligned ring spans without inventing a public runtime/test-control API.
#include "iop/spu2.cpp"
#include <array>

namespace fixture {
std::uint64_t clock = 0, next = 0;
ps2::iop::kernel::JobHandler handler = nullptr;
struct Event {
    std::uint64_t at;
    std::uint32_t kind, arg, read0, count0, read1, count1;
    bool operator==(const Event &) const = default;
};
std::vector<Event> events;
std::vector<std::int16_t> pcm;
unsigned checks = 0, failures = 0;
void check(bool ok, const char *name) {
    ++checks;
    if (!ok) { ++failures; std::printf("FAIL %s\n", name); }
}
void event(std::uint64_t at, std::uint32_t kind, std::uint32_t arg) {
    const auto &a = ps2::iop::spu2::g_cores[0], &b = ps2::iop::spu2::g_cores[1];
    events.push_back({at, kind, arg, a.input_read, a.input_count, b.input_read, b.input_count});
}
void advance() {
    clock = next;
    handler(ps2::iop::kernel::Job{ps2::iop::kernel::kJobSpuTick});
}
}
namespace ps2::iop {
std::uint8_t g_ram[kRamSize + 16] = {};
void bad_span(const char *, std::uint32_t, std::uint64_t, const char *) {}
}
namespace ps2::iop::hw {
void dma_progress(unsigned, std::uint32_t) {}
void raise_interrupt(unsigned line) { fixture::event(fixture::clock, 0xffffffffu, line); }
}
namespace ps2::iop::kernel {
std::uint64_t now() { return fixture::clock; }
void register_job(std::uint32_t kind, JobHandler handler) {
    if (kind == kJobSpuTick) fixture::handler = handler;
}
void schedule(std::uint64_t at, const Job &job) {
    fixture::event(at, job.kind, job.a);
    if (job.kind == kJobSpuTick) fixture::next = at;
}
}
namespace {
namespace spu = ps2::iop::spu2;
using Bus = std::array<std::array<std::int32_t, 2>, 32>;
using Raw = std::array<std::int16_t, 32>;
std::vector<std::uint8_t> state() {
    ps2::state::Writer writer; spu::state(writer); return writer.out;
}
void reset() {
    fixture::clock = fixture::next = 0;
    fixture::events.clear(); fixture::pcm.clear();
    spu::reset();
    spu::set_sink([](const std::int16_t *samples, std::size_t frames) {
        fixture::pcm.insert(fixture::pcm.end(), samples, samples + frames * 2);
    });
}
void compare_span(unsigned id) {
    using fixture::check;
    reset();
    constexpr unsigned counts[] = {0, 1, 3, 4, 5, 7, 31, 32, 33, 512};
    constexpr unsigned reads[] = {0, 1, 508, 509, 511};
    constexpr std::int16_t gains[] = {0, 1, -1, 32767, -32768, 12345, -23456};
    constexpr std::int16_t samples[] = {-32768, -32767, -12345, -1, 0, 1, 12345, 32767};
    const unsigned core = id % 2;
    auto &k = spu::g_cores[core];
    k.input_read = reads[(id / 2) % 5];
    k.input_count = counts[(id / 10) % 10];
    k.bvol[0] = static_cast<std::uint16_t>(gains[(id / 3) % 7]);
    k.bvol[1] = static_cast<std::uint16_t>(gains[(id / 7 + 4) % 7]);
    for (unsigned n = 0; n < 512; ++n) {
        k.input[n][0] = samples[(n + id) % 8];
        k.input[n][1] = samples[(n * 3 + id + 2) % 8];
    }
    spu::Routing route;
    route.input_wet[0] = (id & 4) != 0; route.input_wet[1] = (id & 8) != 0;
    // Interrupts from either core, at the first or fourth frame, just after
    // a vector span, after ring wrap, and outside the consumed range.
    constexpr unsigned irq_offsets[] = {0, 3, 4, 7, 31, 80};
    const unsigned irq_mode = (id / 4) % 8;
    if (irq_mode < 6) {
        auto &irq = spu::g_cores[(id / 5) % 2];
        irq.attr = 0x40;
        irq.irqa = spu::kInputBase[core] + (k.input_read + irq_offsets[irq_mode]) % 512;
    }
    const auto initial0 = spu::g_cores[0], initial1 = spu::g_cores[1];
    Bus dry{}, wet{};
    Raw left{}, right{};
    for (unsigned n = 0; n < 32; ++n) {
        dry[n] = {int(n) * 17001 - 300000, 700000 - int(n) * 17003};
        wet[n] = {int(n) * 11001 - 200000, 500000 - int(n) * 11003};
        left[n] = right[n] = 1234;
    }
    auto scalar_dry = dry, scalar_wet = wet;
    auto scalar_left = left, scalar_right = right;
    for (unsigned n = 0; n < 32; ++n)
        spu::render_input(core, route, scalar_dry[n].data(), scalar_wet[n].data(), scalar_left[n], scalar_right[n]);
    const unsigned expected_read = k.input_read, expected_count = k.input_count;
    const bool irq0 = spu::g_cores[0].irq, irq1 = spu::g_cores[1].irq;
    const auto events = fixture::events;
    const auto scalar_state = id == 99 ? state() : std::vector<std::uint8_t>{};
    spu::g_cores[0] = initial0; spu::g_cores[1] = initial1;
    fixture::events.clear();
    spu::render_inputs(core, route, reinterpret_cast<std::int32_t (*)[2]>(dry.data()),
                       reinterpret_cast<std::int32_t (*)[2]>(wet.data()), left.data(), right.data());
    check(dry == scalar_dry && wet == scalar_wet, "wide dry/wet buses and signed gain rounding equal scalar");
    check(left == scalar_left && right == scalar_right, "raw rings preserve samples and untouched tail");
    check(k.input_read == expected_read && k.input_count == expected_count, "exact input cursor/count");
    check(spu::g_cores[0].irq == irq0 && spu::g_cores[1].irq == irq1 && fixture::events == events,
          "both cores' interrupts observe exact per-sample cursor/count/order");
    if (id == 99) check(state() == scalar_state, "serialized SPU2 state bytes equal scalar");
}
void reg(unsigned off, unsigned value) { spu::write(0x1f900000u + off, value, 2); }
void public_consumer() {
    using fixture::check;
    ps2::audio_clock::configure(true);
    reset();
    // Two full ring halves plus pending work, both cores, real DMA ownership.
    // Source addresses are cached aliases; core 1 also crosses the IOP mirror.
    for (unsigned core = 0; core < 2; ++core) {
        const unsigned address = core ? ps2::iop::kRamSize - 512 : 0x10000;
        for (unsigned chunk = 0; chunk < 3; ++chunk) for (unsigned n = 0; n < 256; ++n) {
            const std::int16_t left = static_cast<std::int16_t>(int(n) * 251 - 32768 + int(chunk) * 19);
            const std::int16_t right = static_cast<std::int16_t>(32767 - int(n) * 193 - int(chunk) * 37);
            std::memcpy(ps2::iop::ram_ptr(address + chunk * 1024 + n * 2), &left, 2);
            std::memcpy(ps2::iop::ram_ptr(address + chunk * 1024 + 512 + n * 2), &right, 2);
        }
        reg(core * 0x400 + 0x1b0, 1u << core);
        reg(0x760 + core * 0x28 + 0xc, core ? 0x8000 : 0x7fff);
        reg(0x760 + core * 0x28 + 0xe, core ? 12345 : 0x8000);
        spu::dma(core, 0x80000000u | address, 768, true, core ? 7 : 4);
    }
    check(spu::g_cores[0].transfers.size() == 1 && spu::g_cores[1].transfers.size() == 1,
          "ADMA retains pending DMA transfers while ring is full");
    for (unsigned n = 0; n < 3; ++n) fixture::advance();
    const auto witness=ps2::audio_clock::snapshot();
    check(witness.valid&&witness.output_frames==96&&witness.sink_frames==96,"actual sink frame witness");
    for(unsigned c=0;c<2;++c){std::printf("clock core %u accepted %llu consumed %llu queued %llu\n",c,(unsigned long long)witness.accepted[c],(unsigned long long)witness.consumed[c],(unsigned long long)witness.queued[c]);check(witness.accepted[c]+witness.padding[c]-witness.discarded[c]-witness.consumed[c]==witness.queued[c]&&witness.consumed[c]==96&&witness.queued[c]==spu::g_cores[c].input_count,"actual ADMA accepted/consumed/queued");}
    const auto saved = state();
    const auto clock = fixture::clock, next = fixture::next;
    const auto pcm_size = fixture::pcm.size();
    fixture::events.clear();
    for (unsigned n = 0; n < 15; ++n) fixture::advance();
    const auto after = state();
    const auto pcm = fixture::pcm;
    const auto events = fixture::events;
    ps2::state::Reader reader(saved.data(), saved.size()); spu::state(reader);
    check(!ps2::audio_clock::snapshot().valid,"state load invalidates unobserved queue baseline");
    fixture::clock = clock; fixture::next = next; fixture::pcm.resize(pcm_size); fixture::events.clear();
    for (unsigned n = 0; n < 15; ++n) fixture::advance();
    check(state() == after && fixture::pcm == pcm && fixture::events == events,
          "pending-transfer state restore reproduces PCM, state and DMA/tick schedule");
    check(fixture::pcm.size() == 18 * 32 * 2 && fixture::next == 19 * 32 * 768,
          "real production sink gets exactly 32 frames/tick on the 768-cycle clock");
    unsigned completed = 0;
    for (const auto &e : fixture::events)
        if (e.kind == ps2::iop::kernel::kJobDmaDone && e.at == 15 * 32 * 768 + 32) ++completed;
    check(completed == 2, "both DMA channels complete at aligned half-ring boundary +32 cycles");
    reset();
    reg(0x1b0, 1); spu::dma(0, 0x10000, 768, true, 4);
    spu::dma_stop(0);
    fixture::events.clear();
    for (unsigned n = 0; n < 18; ++n) fixture::advance();
    check(spu::g_cores[0].input_count == 0 && spu::g_cores[0].transfers.empty(),
          "DMA stop drops queued work and drains only already-owned input");
    check(std::none_of(fixture::events.begin(), fixture::events.end(), [](const auto &e) {
        return e.kind == ps2::iop::kernel::kJobDmaDone;
    }), "stopped pending transfer never invents a completion");
    ps2::audio_clock::configure(true);reset();
    reg(0x1b0,1);spu::dma(0,0x10000,256,true,4);
    const auto before_clear=ps2::audio_clock::snapshot();
    reg(0x1b0,0);const auto cleared=ps2::audio_clock::snapshot();
    check(cleared.valid&&cleared.queued[0]==0&&cleared.discarded[0]==before_clear.queued[0],
          "ADMA-off separately accounts discarded queued frames");
    check(cleared.padding[0]>0,"startup alignment silence is not decoded PCM");
    ps2::audio_clock::configure(false);
}
}
int main() {
    for (unsigned id = 0; id < 100; ++id) compare_span(id);
    public_consumer();
#if defined(AT1_SPU2_INPUT_SSE2)
    const char *backend = "SSE2 + scalar IRQ/tail fallback";
#else
    const char *backend = "portable scalar fallback";
#endif
    std::printf("ADMA input contract: %u/%u passed (%s)\n", fixture::checks - fixture::failures, fixture::checks, backend);
    return fixture::failures ? 1 : 0;
}

