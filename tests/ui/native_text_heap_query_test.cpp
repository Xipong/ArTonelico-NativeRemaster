// The Python runner reuses the existing fixture's exact controlled CPU/clock/
// dispatch prefix, omitting only its unrelated presentation implementation.
#include "heap_kernel_fixture.hpp"
#include "heap_query_source_words.hpp"

namespace {
[[noreturn]] void unexpected_boundary() {
    throw std::runtime_error("unexpected general-kernel/HW boundary");
}
}
// These dependencies are linked by the REAL general syscall handler. The checked
// query must not enter it. Unrelated HW/IO/scheduling boundaries trap if reached.
namespace ps2 {
// Kernel thread teardown has no event-VM owner in this isolated heap fixture.
namespace at1_event_vm { void discard_thread(int) {} }
void save_context(const Cpu &, ThreadContext &) { unexpected_boundary(); }
void load_context(Cpu &, const ThreadContext &) { unexpected_boundary(); }
std::uint64_t frame_count() { unexpected_boundary(); }
std::uint64_t hblank_cycles() { unexpected_boundary(); }
void schedule(int, std::uint64_t, std::function<void()>) { unexpected_boundary(); }
void request_iop_sync() { unexpected_boundary(); }
namespace crash { std::atomic<std::uint64_t> g_last_syscall{}; }
namespace hw {
std::uint64_t g_slow_seq{};
void set_video_mode(std::uint32_t, std::uint32_t, std::uint32_t) { unexpected_boundary(); }
bool intc_set_mask(unsigned, bool) { unexpected_boundary(); }
bool dmac_set_mask(unsigned, bool) { unexpected_boundary(); }
std::uint64_t graphics_status() { unexpected_boundary(); }
std::uint64_t graphics_interrupt_mask() { unexpected_boundary(); }
void set_graphics_interrupt_mask(std::uint64_t) { unexpected_boundary(); }
}
namespace sif {
int dma_stat(std::uint32_t) { unexpected_boundary(); }
std::uint32_t set_dma(std::uint32_t, std::uint32_t) { unexpected_boundary(); }
void packet_processed() { unexpected_boundary(); }
void set_reg(std::uint32_t, std::uint32_t) { unexpected_boundary(); }
std::uint32_t get_reg(std::uint32_t) { unexpected_boundary(); }
}
}

namespace {
constexpr std::pair<unsigned, unsigned> kSafePoints[]{
    {0x13f2e8, 0xae300040}, {0x18bdd0, 0x27bdffb0},
    {0x132af0, 0x27bdf780}, {0x13233c, 0x27bdf790},
    {0x12d638, 0x0c04b0a9},
};
constexpr unsigned kQueryWords[]{0x3430c0, 0x3430c4, 0x3430c8, 0x3430cc, 0x343830, 0x343834};

void fresh() {
    setup();
    seed_heap_query_words();
    dispatch_mode = 0;
    g_recipe_call = false;
    g_semas.clear(); index_semas(); g_alarms.clear();
    current()->heap = 0x1800000;
    crash::g_last_syscall.store(0);
    hw::g_slow_seq = 0x12345678;
}

// Full CPU/RAM and thread bytes, plus scheduler/clock sentinels. Thread padding
// is captured with memcpy rather than relying on map-copy equality semantics.
struct PassiveState {
    Cpu cpu = g_cpu;
    std::vector<std::uint8_t> ram{g_ram, g_ram + kRamSize};
    std::vector<std::uint8_t> spr{g_spr, g_spr + kScratchpadSize};
    std::map<int, std::array<std::uint8_t, sizeof(Thread)>> threads;
    std::map<int, std::array<std::uint8_t, sizeof(Alarm)>> alarms;
    std::vector<int> pending = g_pending_alarms;
    std::vector<std::uint32_t> calls = g_guest_calls;
    std::uint64_t time = now(), clock = clock_base, slow = hw::g_slow_seq, order = g_order;
    std::int64_t budget_given = given;
    int identity = g_current;
    bool reschedule = g_reschedule, in_handler = g_in_handler, text_call = g_text_call;
    bool attempted = g_text_attempted, owned = g_text_owned;
    std::uint64_t general = crash::g_last_syscall.load();
    PassiveState() {
        for (auto &[id, t] : g_threads) std::memcpy(threads[id].data(), &t, sizeof t);
        for (auto &[id, a] : g_alarms) std::memcpy(alarms[id].data(), &a, sizeof a);
    }
    void unchanged(bool allow_v0 = false) const {
        auto expected = cpu;
        if (allow_v0) expected.r[2].sd[0] = current()->heap;
        check(!std::memcmp(&expected, &g_cpu, sizeof expected), "syscall CPU changed beyond v0");
        check(std::equal(ram.begin(), ram.end(), g_ram) && std::equal(spr.begin(), spr.end(), g_spr), "query changed RAM/scratchpad");
        check(threads.size() == g_threads.size(), "query changed thread count");
        for (auto &[id, bytes] : threads) {
            auto it = g_threads.find(id);
            check(it != g_threads.end() && !std::memcmp(bytes.data(), &it->second, sizeof(Thread)), "query changed thread/heap/wait");
        }
        check(alarms.size() == g_alarms.size(), "query consumed alarm");
        for (auto &[id, bytes] : alarms) {
            auto it = g_alarms.find(id);
            check(it != g_alarms.end() && !std::memcmp(bytes.data(), &it->second, sizeof(Alarm)), "query changed alarm");
        }
        check(pending == g_pending_alarms && calls == g_guest_calls && reschedule == g_reschedule &&
              identity == g_current && order == g_order, "query serviced scheduler/guest callbacks");
        check(time == now() && clock == clock_base && budget_given == given, "query changed clock/budget");
        check(slow == hw::g_slow_seq && general == crash::g_last_syscall.load(), "query entered general syscall handler");
        check(in_handler == g_in_handler && text_call == g_text_call && attempted == g_text_attempted && owned == g_text_owned,
              "query unlatched checked-call state");
    }
};

void ready_query() {
    fresh();
    g_text_call = g_in_handler = g_text_attempted = true;
    g_guest_calls = {0x100388};
    g_cpu.pc = 0x3430c8;
    g_cpu.r[3].sd[0] = 0x3e;
    g_cpu.r[31].sd[0] = 0x343838;
    g_cpu.r[4].sd[0] = g_cpu.r[5].sd[0] = 0x26000; // observed large-pool request
    // These must remain pending, not be serviced by the read-only shortcut.
    g_reschedule = true;
    g_pending_alarms = {7};
    g_alarms[7] = Alarm{0x180000, 0x1234, 0xa7ea70, 0};
    st32(kSyscallTable + 0x3e * 4, 0x180000); // custom handlers must also be bypassed
}

void query_contract() {
    for (unsigned heap : {0xd27c70u, 0x1800000u, kRamSize}) {
        ready_query(); current()->heap = heap;
        const PassiveState saved;
        ps2::syscall(g_cpu, 0x3430c4);
        saved.unchanged(true);
        check(!stopped, "valid EndOfHeap halted");
    }
    // Each refusal differs from the accepted fixture by one guard only.
    unsigned fatal_cases = 0;
    for (unsigned guard = 0; guard < 19; ++guard) {
        ready_query(); unsigned pc = 0x3430c4;
        switch (guard) {
        case 0: pc += 4; break;
        case 1: g_cpu.pc += 4; break;
        case 2: g_cpu.r[31].sd[0] += 4; break;
        case 3: g_cpu.r[28].sd[0] += 4; break;
        case 4: g_in_handler = false; break;
        case 5: g_guest_calls.clear(); break;
        case 6: g_guest_calls.push_back(0x3437e0); break;
        case 7: g_guest_calls[0] = 0x3437e0; break;
        case 8: g_threads.clear(); break;
        case 9: current()->heap = 0xd27c6f; break;
        case 10: current()->heap = kRamSize + 1; break;
        case 11: g_cpu.r[3].sd[0] = 0x3d; break; // SetupHeap must NOT mutate heap
        case 12: g_cpu.r[3].sd[0] = 0xdead; break;
        default: st32(kQueryWords[guard - 13], ld32(kQueryWords[guard - 13]) ^ 1u); break;
        }
        const PassiveState saved;
        bool fatal = false;
        try { ps2::syscall(g_cpu, pc); }
        catch (const std::runtime_error &e) { fatal = std::string(e.what()).find("AT1 heap syscall/partial state") != std::string::npos; }
        check(fatal && stopped && g_text_call, "unknown/mutating/changed query did not fail cold-boot-fatal");
        saved.unchanged(); ++fatal_cases;
    }
    // Control: the same mutating number is handled normally outside a checked call.
    fresh(); g_cpu.r[3].sd[0] = 0x3d; g_cpu.r[4].sd[0] = 0xe00000; g_cpu.r[5].sd[0] = 0x1000;
    ps2::syscall(g_cpu, 0x3430c4);
    check(current()->heap == 0xe01000 && g_cpu.r[2].w[0] == 0xe01000 && crash::g_last_syscall.load() == ((0x3dull << 32) | 0x3430c4) &&
          hw::g_slow_seq == 0x12345679, "normal SetupHeap control failed");
    std::cout << "EndOfHeap v0-only + fatal narrow guards PASS; accepted=3 fatal=" << fatal_cases << " normal-SetupHeap=1\n";
}

void safe_point_contract() {
    unsigned accepted = 0, refused = 0;
    const TextProtectedSpan protect[]{{0x180000, 0x1000}};
    for (auto [pc, word] : kSafePoints) {
        fresh(); auto saved = g_cpu; unsigned base = 0; std::string why;
        check(allocate_text_blob(g_cpu, pc, 256, protect, base, why), why.c_str());
        check(base == 0xe00010 && g_text_owned && !g_text_call && !g_in_handler, "safe-point actual allocator result");
        saved.pc = pc; saved.budget = g_cpu.budget;
        check(!std::memcmp(&saved, &g_cpu, sizeof saved), "safe-point full CPU restoration");
        ++accepted;
        // An adjacent PC with a perfectly valid word is still not an admitted seam.
        for (unsigned other : {pc - 4, pc + 4, 0x140000u}) {
            fresh(); st32(other, word); unsigned ignored; std::string error;
            const PassiveState before;
            check(!allocate_text_blob(g_cpu, other, 256, protect, ignored, error) && !stopped && !g_text_attempted,
                  "unknown/neighbor safe-point admitted");
            before.unchanged(); ++refused;
        }
        for (unsigned bad : {word ^ 1u, 0u}) {
            fresh(); st32(pc, bad); unsigned ignored; std::string error;
            const PassiveState before;
            check(!allocate_text_blob(g_cpu, pc, 256, protect, ignored, error) && !stopped && !g_text_attempted,
                  "safe-point opcode drift admitted");
            before.unchanged(); ++refused;
        }
    }
    fresh(); current()->wait = kWaitSleep; unsigned ignored; std::string error;
    const PassiveState waiting;
    check(!allocate_text_blob(g_cpu, 0x132af0, 256, protect, ignored, error) && !stopped && !g_text_attempted,
          "waiting thread safe-point admitted");
    waiting.unchanged();
    // Existing production fixture's mode 4 changes wait_id during dispatch.
    fresh(); dispatch_mode = 4; bool fatal = false;
    try { allocate_text_blob(g_cpu, 0x13233c, 256, protect, ignored, error); }
    catch (const std::runtime_error &) { fatal = true; }
    check(fatal && stopped && g_text_call && g_text_attempted && !g_text_owned && current()->wait_id == 1,
          "partial allocator wait-identity change was not fatal/latched");
    std::cout << "exact five safe-points + opcode/neighbor refusals PASS; accepted=" << accepted
              << " refused=" << refused << " waiting-preflight=1 partial-wait-fatal=1\n";
}

void sbrk_contract() {
    constexpr unsigned brk_word = 0x8d0000u - 30316u, initial_brk = 0xe20000, sp = 0x17f0000;
    for (unsigned increment : {0u, 0x26000u}) {
        fresh(); g_text_call = g_in_handler = g_text_attempted = true; g_guest_calls = {0x100388};
        st32(brk_word, initial_brk); g_cpu.r[4].sd[0] = increment;
        set_budget(g_cpu, 1000000);
        g_cpu.pc = 0x3437e0; g_cpu.r[31].sd[0] = kHandlerReturn; g_cpu.r[29].sd[0] = sp;
        auto saved = g_cpu; auto thread = *current();
        std::vector<std::uint8_t> ram(g_ram, g_ram + kRamSize);
        const auto started = now(), slow = hw::g_slow_seq;
        for (unsigned n = 0; g_cpu.pc != kHandlerReturn; ++n) {
            check(n < 8, "original _sbrk slice did not finish"); sliced_dispatch(g_cpu, 0);
        }
        check(g_cpu.r[2].w[0] == initial_brk && ld32(brk_word) == initial_brk + increment, "original _sbrk return/program break");
        for (unsigned r : {16u, 17u, 18u, 28u, 29u})
            check(!std::memcmp(&saved.r[r], &g_cpu.r[r], sizeof(Reg128)), "original _sbrk callee-saved ABI");
        check(g_cpu.cop0[12] == saved.cop0[12] && now() > started, "original _sbrk interrupt/clock balance");
        check(!std::memcmp(&thread, current(), sizeof thread) && g_guest_calls == std::vector<std::uint32_t>{0x100388},
              "original _sbrk changed kernel thread/heap/call ownership");
        check(!stopped && !crash::g_last_syscall.load() && hw::g_slow_seq == slow && !g_reschedule && g_pending_alarms.empty(),
              "original _sbrk escaped narrow query");
        // Only the actual _sbrk stack frame and its program-break word may change.
        std::copy(g_ram + sp - 64, g_ram + sp, ram.begin() + sp - 64);
        std::copy(g_ram + brk_word, g_ram + brk_word + 4, ram.begin() + brk_word);
        check(std::equal(ram.begin(), ram.end(), g_ram), "original _sbrk changed unrelated RAM");
    }
    std::cout << "actual original AOT _sbrk -> EndOfHeap PASS; increments=0,0x26000; real kernel, controlled heap/clock\n";
}

void allocator_guard_contract() {
    // Keep this lane focused on the allocator, not proportional text layout.
    const TextProtectedSpan protect[]{{0x180000, 0x1000}};
    unsigned base; std::string error;
    for (int mode : {1, 2, 3, 4, 6, 7, 8}) {
        fresh(); dispatch_mode = mode;
        const TextProtectedSpan alias[]{{0xe00010, 256}};
        bool fatal = false;
        try {
            allocate_text_blob(g_cpu, 0x13f2e8, 256,
                               mode == 6 ? std::span<const TextProtectedSpan>(alias) : std::span<const TextProtectedSpan>(protect),
                               base, error);
        } catch (const std::runtime_error &) { fatal = true; }
        check(fatal && stopped && g_text_call && g_in_handler && g_text_attempted && !g_text_owned,
              "allocator timeout/span/alias/wait failure did not remain fatal");
    }
    // A large padded blob is accepted as a single request (controlled dispatcher,
    // NOT a claim that this synthetic pointer came from the real malloc path).
    fresh(); dispatch_mode = 6;
    check(allocate_text_blob(g_cpu, 0x132af0, 0x26000, protect, base, error) && base == 0xe00010,
          "large complete-blob request was refused");
    fresh(); dispatch_mode = 5;
    check(!allocate_text_blob(g_cpu, 0x13f2e8, 256, protect, base, error) && !stopped &&
          !g_text_call && g_text_attempted, "completed NULL allocation became fatal");
    for (unsigned bytes : {0u, 15u, (4u << 20) + 16u}) {
        fresh(); const PassiveState saved;
        check(!allocate_text_blob(g_cpu, 0x13f2e8, bytes, protect, base, error) && !stopped && !g_text_attempted,
              "blob size/quantum guard admitted");
        saved.unchanged();
    }
    std::cout << "allocator timeout/span/alias/wait fatal + large-blob/NULL/size guards PASS; fatal=7 size-refusals=3\n";
}
}

int main(int argc, char **argv) {
    try {
        check(argc == 2, "expected query/safe-points/sbrk/allocator-guards");
        const std::string mode = argv[1];
        if (mode == "query") query_contract();
        else if (mode == "safe-points") safe_point_contract();
        else if (mode == "sbrk") sbrk_contract();
        else if (mode == "allocator-guards") allocator_guard_contract();
        else check(false, "unknown test mode");
        return 0;
    } catch (const std::exception &e) { std::cerr << "FAIL " << e.what() << '\n'; return 1; }
}
