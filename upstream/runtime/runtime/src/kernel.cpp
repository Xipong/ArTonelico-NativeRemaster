#include "kernel.hpp"
#include "dispatch_cache.hpp"

#include "hw.hpp"
#include "load_stats.hpp"
#include "iop/sif.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include "ps2/state.hpp"
#include "ps2/pace.hpp"
#include "ipu/ipu.hpp"
#include "ps2/crash.hpp"
#include "ps2/text_guest_heap.hpp"
#include "ps2/recipe_pointer_setter.hpp"
#include "ps2/items_category_setter.hpp"
#include "ps2/items_confirmation_setter.hpp"
#include "ps2/battle_pointer_setter.hpp"
#include "at1_battle_pointer.hpp"
#include <chrono>
#include <thread>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <vector>

#ifdef AT1_HSE_SHADOW
namespace ps2::at1_hse_shadow { void interrupt() noexcept; }
#endif

namespace ps2::kernel {

namespace {

enum Status { kRun = 1, kReady = 2, kWait = 4, kSuspend = 8, kWaitSuspend = 12, kDormant = 16 };
// kWaitPace: held by the picture pace (ps2/pace.hpp) until the vertical blank in wait_id. On a PS2 the thread would still be
// working, so the game sees it as ready, never as waiting.
enum WaitType { kWaitNone, kWaitSleep, kWaitSema, kWaitPace };

constexpr std::uint32_t kKernelStackTop = 0x00080000u;
constexpr std::uint32_t kSyscallTable = 0x00001800u;
constexpr std::uint32_t kContextReserve = 0x2A0u;
constexpr int kMaxPriority = 128;

struct Thread {
    int id{};
    int status{kDormant};
    int priority{};
    int init_priority{};
    std::uint32_t entry{};
    std::uint32_t stack{};
    std::uint32_t stack_size{};
    std::uint32_t gp{};
    std::uint32_t heap{};
    std::uint32_t option{};
    std::uint32_t attr{};
    int wakeups{};
    WaitType wait{kWaitNone};
    int wait_id{};
    std::uint64_t order{};
    ThreadContext context{};
};

struct Semaphore {
    int count{};
    int max{};
    int init{};
    std::uint32_t attr{};
    std::uint32_t option{};
    std::deque<int> waiters;
};

struct Handler {
    int id{};
    std::uint32_t cause{};
    std::uint32_t address{};
    std::uint32_t arg{};
    std::uint32_t gp{};
};

struct Alarm {
    std::uint32_t callback{};
    std::uint32_t arg{};
    std::uint32_t gp{};
    std::uint64_t due{};
};

std::map<int, Thread> g_threads;
std::array<std::uint64_t,256> g_thread_incarnations{};
std::uint64_t g_machine_incarnation=1, g_thread_serial=0;
void renew_machine_incarnation() noexcept {
    if (g_machine_incarnation==UINT64_MAX) g_machine_incarnation=0;
    else if (g_machine_incarnation) ++g_machine_incarnation;
    g_thread_incarnations.fill(0);
}
void renew_thread_incarnation(int id) noexcept {
    if (id>0 && id<static_cast<int>(g_thread_incarnations.size()))
        g_thread_incarnations[id]=g_thread_serial==UINT64_MAX ? 0 : ++g_thread_serial;
}
std::map<int, Semaphore> g_semas;
// The semaphores with an id below 256 (all that a game can create) by id, so signal and wait need no map lookup. The map's nodes
// do not move, so the pointers hold until the map changes; every change calls index_semas() (follows upstream e2fdb49). Not part of
// a save state: it is rebuilt from the map after a load.
std::array<Semaphore *, 256> g_sema_index{};

void index_semas() {
    g_sema_index.fill(nullptr);
    for (auto &[id, sema] : g_semas)
        if (id >= 0 && id < 256) g_sema_index[static_cast<std::size_t>(id)] = &sema;
}

Semaphore *find_sema(int id) {
    if (id >= 0 && id < 256) return g_sema_index[static_cast<std::size_t>(id)];
    const auto it = g_semas.find(id);
    return it == g_semas.end() ? nullptr : &it->second;
}
std::vector<Handler> g_intc_handlers;
std::vector<Handler> g_dmac_handlers;
std::map<int, Alarm> g_alarms;
int g_current = 0;
int g_next_handler = 1;
std::uint64_t g_order = 0;
bool g_in_handler = false;
std::thread::id g_ee_thread;
bool g_text_call = false, g_text_attempted = false, g_text_owned = false;
bool g_recipe_call = false, g_battle_call = false;
std::vector<std::uint32_t> g_guest_calls;
bool g_reschedule = false;
std::vector<int> g_pending_alarms;
std::uint32_t g_vsync_flag = 0, g_vsync_data = 0;
std::uint32_t g_osd_config = 0;
// The picture pace (ps2/pace.hpp). A hold that is due is noted here and served at the next safe point (service()), where the
// thread's place in its code is exact: the thread that changed the shown buffer, or, for a change made in an interrupt handler,
// the thread that runs after the handler (-1 until then). g_pace_until is 0 when no hold is due.
pace::Hold g_pace;
pace::Count g_pace_count;
std::uint64_t g_pace_until = 0;
int g_pace_thread = 0;
std::uint64_t g_pace_decoded = 0;  // the decoder's commands at the last refresh
int g_pace_held = 0;  // threads in kWaitPace (a hint for on_vblank_start, counted again there)

template <typename Map>
int lowest_free(const Map &map, int limit, int first = 1) {
    for (int id = first; id < limit; ++id)
        if (!map.count(id)) return id;
    return -1;
}

std::uint32_t arg(const Cpu &c, int i) { return c.r[4 + i].w[0]; }
void ret(Cpu &c, std::int64_t v) { c.r[2].sd[0] = v; }

Thread *current() {
    auto it = g_threads.find(g_current);
    return it == g_threads.end() ? nullptr : &it->second;
}

Thread *thread(int id) {
    if (id == 0) return current();
    auto it = g_threads.find(id);
    return it == g_threads.end() ? nullptr : &it->second;
}

void make_ready(Thread &t) {
    t.status = kReady;
    t.order = ++g_order;
    g_reschedule = true;
}

Thread *best_ready() {
    Thread *best = nullptr;
    for (auto &[id, t] : g_threads) {
        if (t.status != kReady && t.status != kRun) continue;
        if (!best || t.priority < best->priority || (t.priority == best->priority && t.order < best->order)) best = &t;
    }
    return best;
}

void switch_to(Cpu &c, Thread *next) {
    Thread *cur = current();
    if (cur == next) return;
    if (cur && (cur->status == kRun || cur->status == kReady || cur->status == kWait || cur->status == kSuspend || cur->status == kWaitSuspend)) {
        save_context(c, cur->context);
        if (cur->status == kRun) cur->status = kReady;
    }
    if (next) {
        next->status = kRun;
        g_current = next->id;
        load_context(c, next->context);
        if (g_options.trace_threads) std::fprintf(stderr, "[thread] -> %d at 0x%08X\n", next->id, next->context.pc);
    } else {
        g_current = 0;
        c.pc = kIdle;
        if (g_options.trace_threads) std::fprintf(stderr, "[thread] -> idle\n");
    }
    c.pc |= kUnwind;
}

void reschedule(Cpu &c) {
    g_reschedule = false;
    if (g_in_handler) return;
    Thread *cur = current();
    // A running thread that suspended itself stays suspended only if another thread can take over; with none
    // ready it keeps the processor and runs again.
    if (cur && cur->status == kSuspend && !best_ready()) cur->status = kRun;
    Thread *best = best_ready();
    if (best == cur && cur && cur->status == kRun) return;
    switch_to(c, best);
}

void block_current(Cpu &c, WaitType type, int id) {
    Thread *t = current();
    t->status = kWait;
    t->wait = type;
    t->wait_id = id;
    save_context(c, t->context);
    reschedule(c);
}

void release(Thread &t, std::int64_t result) {
    t.wait = kWaitNone;
    t.context.r[2].sd[0] = result;
    if (t.status == kWaitSuspend) t.status = kSuspend;
    else make_ready(t);
}

std::uint32_t run_guest(Cpu &c, std::uint32_t address, std::uint32_t a0, std::uint32_t a1, std::uint32_t a2, std::uint32_t gp,
                        std::uint32_t a3 = 0) {
    // ThreadContext intentionally contains guest registers, not the host
    // relocation base. A nested module callback must not change its caller's.
    struct RestoreBase {
        Cpu &cpu;
        std::uint32_t saved;
        ~RestoreBase() { cpu.base = saved; }
    } restore_base{c, c.base};
    ThreadContext saved;
    save_context(c, saved);
    const bool nested = g_in_handler;
#ifdef AT1_HSE_SHADOW
    at1_hse_shadow::interrupt();
#endif
    g_in_handler = true;
    const std::uint32_t status = c.cop0[12];
    c.cop0[12] = (status & ~0x10001u) | 0x2u;
    c.r[4].sd[0] = static_cast<std::int32_t>(a0);
    c.r[5].sd[0] = static_cast<std::int32_t>(a1);
    c.r[6].sd[0] = static_cast<std::int32_t>(a2);
    c.r[7].sd[0] = static_cast<std::int32_t>(a3);
    if (gp) c.r[28].sd[0] = static_cast<std::int32_t>(gp);
    c.r[29].sd[0] = static_cast<std::int32_t>(kKernelStackTop - (nested ? 0x4000u : 0u));
    c.r[31].sd[0] = static_cast<std::int32_t>(kHandlerReturn);
    c.pc = address;
    g_guest_calls.push_back(address);
    while (!halted()) {
        c.pc &= ~kUnwind;
        if (c.pc == kHandlerReturn) break;
        if (c.budget <= 0) set_budget(c, 20000);
        dispatch(c, 0, 0);
    }
    g_guest_calls.pop_back();
    const std::uint32_t result = c.r[2].w[0];
    load_context(c, saved);
    c.cop0[12] = status;
    g_in_handler = nested;
    return result;
}

void run_intc(Cpu &c, unsigned cause) {
    hw::intc_ack(cause);
    const std::vector<Handler> handlers = g_intc_handlers;
    for (const Handler &h : handlers) {
        if (h.cause != cause) continue;
        const std::int32_t result = static_cast<std::int32_t>(run_guest(c, h.address, cause, h.arg, 0, h.gp));
        if (result < 0) break;
    }
}

void run_dmac(Cpu &c, unsigned channel) {
    hw::dmac_ack(channel);
    static const bool trace = std::getenv("PS2_TRACE_DMA") != nullptr;
    if (trace) std::fprintf(stderr, "[dmac] interrupt ch%u thread %d\n", channel, g_current);
    const std::vector<Handler> handlers = g_dmac_handlers;
    for (const Handler &h : handlers) {
        if (h.cause != channel) continue;
        const std::int32_t result = static_cast<std::int32_t>(run_guest(c, h.address, channel, h.arg, 0, h.gp));
        if (result < 0) break;
    }
}

bool interrupts_enabled() {
    const std::uint32_t status = g_cpu.cop0[12];
    return (status & 0x10001u) == 0x10001u && !(status & 6u);
}

void add_handler(Cpu &c, std::vector<Handler> &list) {
    Handler h{g_next_handler++, arg(c, 0), arg(c, 1), arg(c, 3), c.r[28].w[0]};
    const auto next = static_cast<std::int32_t>(arg(c, 2));
    if (next == 0) list.insert(list.begin(), h);
    else if (next == -1) list.push_back(h);
    else {
        auto it = std::find_if(list.begin(), list.end(), [&](const Handler &x) { return x.id == next; });
        list.insert(it, h);
    }
    ret(c, h.id);
}

void remove_handler(Cpu &c, std::vector<Handler> &list) {
    const int id = static_cast<int>(arg(c, 1));
    const auto end = std::remove_if(list.begin(), list.end(), [&](const Handler &h) { return h.id == id; });
    const bool found = end != list.end();
    list.erase(end, list.end());
    // The console returns the handler id when it removed a handler and a negative number when there was none. Silent Hill 2's
    // film player depends on it: it re-enables the vertical blank interrupt only when the removal returned non-zero.
    ret(c, found ? id : -1);
}

void fire_alarm(int id);

void arm_alarm(int id) {
    schedule(hw::kEventCount + id, g_alarms[id].due, [id]() { fire_alarm(id); });
}

void fire_alarm(int id) {
    if (g_alarms.count(id)) g_pending_alarms.push_back(id);
}

void run_alarms(Cpu &c) {
    while (!g_pending_alarms.empty()) {
        const int id = g_pending_alarms.front();
        g_pending_alarms.erase(g_pending_alarms.begin());
        auto it = g_alarms.find(id);
        if (it == g_alarms.end()) continue;
        const Alarm alarm = it->second;
        g_alarms.erase(it);
        run_guest(c, alarm.callback, static_cast<std::uint32_t>(id), static_cast<std::uint32_t>(now() / hblank_cycles()), alarm.arg, alarm.gp);
        g_reschedule = true;
    }
}

int create_thread(Cpu &c) {
    const std::uint32_t p = arg(c, 0);
    Thread t;
    t.id = lowest_free(g_threads, 256);
    if (t.id < 0) return -1;
    t.status = kDormant;
    t.entry = ld32(p + 4);
    t.stack = ld32(p + 8);
    t.stack_size = ld32(p + 12);
    t.gp = ld32(p + 16);
    t.init_priority = t.priority = static_cast<int>(ld32(p + 20));
    t.attr = ld32(p + 28);
    t.option = ld32(p + 32);
    t.heap = current() ? current()->heap : 0;
    g_threads[t.id] = t;
    if (g_options.trace_threads || g_options.trace_syscalls)
        std::fprintf(stderr, "[thread] create %d entry 0x%08X stack 0x%08X+0x%X prio %d\n", t.id, t.entry, t.stack, t.stack_size, t.priority);
    return t.id;
}

void reset_thread(Thread &t, std::uint32_t argument) {
    renew_thread_incarnation(t.id);
    std::memset(&t.context, 0, sizeof t.context);
    t.context.pc = t.entry;
    t.context.r[4].sd[0] = static_cast<std::int32_t>(argument);
    t.context.r[28].sd[0] = static_cast<std::int32_t>(t.gp);
    t.context.r[29].sd[0] = static_cast<std::int32_t>(t.stack + t.stack_size - kContextReserve);
    t.context.r[31].sd[0] = static_cast<std::int32_t>(kIdle);
    t.priority = t.init_priority;
    t.wakeups = 0;
    t.wait = kWaitNone;
}

// A thread that ends, by exit or by termination, goes back to its initial priority.
void make_dormant(Thread &t) {
    if (t.id>0 && t.id<static_cast<int>(g_thread_incarnations.size())) g_thread_incarnations[t.id]=0;
    t.status = kDormant;
    t.wait = kWaitNone;
    t.priority = t.init_priority;
}

void exit_current(Cpu &c, bool remove) {
    Thread *t = current();
    if (!t) return;
    make_dormant(*t);
    if (remove) {
        g_threads.erase(t->id);
        g_current = 0;
    }
    // With no thread left that is not dormant, nothing can run again (a handler cannot start a thread), and the
    // console would idle for good. ps2sdk's startup code ends a program this way: the main thread ends with
    // ExitDeleteThread and the thread it waited for just returns.
    if (std::all_of(g_threads.begin(), g_threads.end(), [](const auto &entry) { return entry.second.status == kDormant; })) {
        halt("Exit");
        return;
    }
    reschedule(c);
    // ExitDeleteThread has erased the running thread, so reschedule() finds "no thread" before and after (nothing else is
    // ready, the others wait for an interrupt handler) and leaves everything as it is: the caller would run on after the call
    // that must never return. The console idles until a handler wakes a thread.
    if (remove && !g_in_handler && g_current == 0) {
        c.pc = kIdle | kUnwind;
        if (g_options.trace_threads) std::fprintf(stderr, "[thread] -> idle\n");
    }
}

void write_thread_status(int id, std::uint32_t p) {
    Thread *t = thread(id);
    if (!t || !p) return;
    const bool held = t->wait == kWaitPace;  // working on a PS2: ready (or suspended), not waiting
    st32(p + 0, static_cast<std::uint32_t>(held ? (t->status == kWaitSuspend ? kSuspend : kReady) : t->status));
    st32(p + 4, t->entry);
    st32(p + 8, t->stack);
    st32(p + 12, t->stack_size);
    st32(p + 16, t->gp);
    st32(p + 20, static_cast<std::uint32_t>(t->init_priority));
    st32(p + 24, static_cast<std::uint32_t>(t->priority));
    st32(p + 28, t->attr);
    st32(p + 32, t->option);
    st32(p + 36, t->wait == kWaitSema ? 2u : t->wait == kWaitSleep ? 1u : 0u);
    st32(p + 40, held ? 0u : static_cast<std::uint32_t>(t->wait_id));
    st32(p + 44, static_cast<std::uint32_t>(t->wakeups));
}

void signal_sema(Cpu &c, int id, bool interrupt) {
    Semaphore *found = find_sema(id);
    if (!found) {
        ret(c, -1);
        return;
    }
    Semaphore &s = *found;
    ret(c, id);
    if (!s.waiters.empty()) {
        const int waiter = s.waiters.front();
        s.waiters.pop_front();
        if (Thread *t = thread(waiter)) release(*t, id);
        if (!interrupt) reschedule(c);
    } else {
        ++s.count;
    }
}

void wait_sema(Cpu &c, int id) {
    Semaphore *found = find_sema(id);
    if (!found) {
        ret(c, -1);
        return;
    }
    Semaphore &s = *found;
    ret(c, id);
    if (s.count > 0) {
        --s.count;
        return;
    }
    if (g_in_handler) {
        std::fprintf(stderr, "[kernel] WaitSema(%d) inside an interrupt handler (ra 0x%08X, thread %d, handler 0x%08X)\n", id, c.r[31].w[0], g_current, g_guest_calls.empty() ? 0u : g_guest_calls.back());
        return;
    }
    s.waiters.push_back(g_current);
    block_current(c, kWaitSema, id);
}

const char *syscall_name(std::uint32_t n);

}

bool allocate_text_blob(Cpu &c, std::uint32_t continuation, std::uint32_t bytes,
                        std::span<const TextProtectedSpan> protected_spans,
                        std::uint32_t &base, std::string &error) {
    base = 0; error.clear();
    auto refuse = [&](const char *s) { error = s; return false; };
    auto ram = [](std::uint32_t p, std::uint64_t n) { return p >= 0x100000 && p < kRamSize && n <= kRamSize-p; };
    auto overlaps = [](std::uint32_t p, std::uint32_t n, std::uint32_t q, std::uint32_t m) {
        return std::uint64_t(p) < std::uint64_t(q)+m && std::uint64_t(q) < std::uint64_t(p)+n;
    };
    Thread *t = current();
    if (&c != &g_cpu || std::this_thread::get_id() != g_ee_thread || !t || t->status != kRun || t->wait != kWaitNone)
        return refuse("text heap requires real CPU/running EE thread, not waiting");
    std::uint32_t expected=0;
    switch(continuation){
        case 0x13f2e8:expected=0xae300040;break; // dialogue before measure
        case 0x18bdd0:expected=0x27bdffb0;break; // source-bound EVD choices
        case 0x132af0:expected=0x27bdf780;break; // UI measure before prologue
        case 0x13233c:expected=0x27bdf790;break; // UI draw before prologue
    }
    if (!expected || c.r[28].w[0] != 0xa7ea70 || ld32(continuation) != expected)
        return refuse("text heap exact retail continuation/GP binding");
    if (g_text_call || g_recipe_call || g_battle_call || g_in_handler || !g_guest_calls.empty() || g_reschedule || !g_pending_alarms.empty() || halted())
        return refuse("text heap handler/reentrancy/scheduler guard");
    if (g_text_attempted) return refuse("text heap one attempt per process");
    if (!bytes || bytes > (4u<<20) || (bytes & 15)) return refuse("text blob padded size bound");
    if (!ram(c.r[29].w[0], 16) || (c.r[29].w[0] & 15) || (c.cop0[12] & 7) != 1)
        return refuse("text heap stack/exception/interrupt guard");
    for (auto s : protected_spans) if (!ram(s.address, s.size)) return refuse("text protected span bound");
    const auto heap = ld32(0x8fb7f8);
    if (!ram(heap, 16) || ld32(0x8fbc58) != 0 || ld32(0x8fbc5c) != 0 || !ld32(0x8fb808) || !ld32(0x8fb80c))
        return refuse("text heap not initialized or allocator critical section held");
    if (ld32(0x100388) != 0x27bdfff0 || !has_code(0x100388) || !has_code(0x3d5350))
        return refuse("text allocator code binding/coverage");
    // Save the ENTIRE EE ABI, not ThreadContext's partial thread-switch subset.
    // Only budget/time is intentionally not rolled back. No allocation on a Cpu copy.
    const Cpu saved = c;
    const int identity = g_current, wait_id = t->wait_id;
    const auto started = now();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
    g_text_attempted = g_text_call = g_in_handler = true;
    g_guest_calls.push_back(0x100388);
    c.r[4].sd[0] = 16; c.r[5].sd[0] = bytes; c.r[6].sd[0] = c.r[7].sd[0] = 0;
    c.r[29].sd[0] = kKernelStackTop; c.r[31].sd[0] = kHandlerReturn;
    c.pc = 0x100388;
    set_budget(c, 20000); // advances the real global clock from the caller's budget
    auto fatal = [&](const char *s) -> void {
        // Guest heap metadata MAY be partially changed: never restore & fall through.
        halt(s); throw std::runtime_error(s);
    };
    try {
        unsigned dispatches = 0;
        for (;;) {
            c.pc &= ~kUnwind;
            if (c.pc == kHandlerReturn) break;
            if (halted() || now()-started > 2000000 || std::chrono::steady_clock::now() >= deadline || ++dispatches > 512)
                fatal("AT1 text allocator incomplete/timeout; heap consistency unknown");
            if (g_current != identity || current() != t || t->status != kRun || t->wait != kWaitNone || t->wait_id != wait_id)
                fatal("AT1 text allocator changed thread/wait identity");
            if (c.budget <= 0) set_budget(c, 20000);
            dispatch(c, 0, 0);
        }
        if (halted() || now()-started > 2000000 || std::chrono::steady_clock::now() >= deadline ||
            g_current != identity || current() != t || t->status != kRun || t->wait != kWaitNone || t->wait_id != wait_id ||
            ld32(0x8fbc58) != 0 || ld32(0x8fbc5c) != 0 || c.cop0[12] != saved.cop0[12] || ld32(0x8fb7f8) != heap)
            fatal("AT1 text allocator return/interrupt/heap invariant failed");
        const auto result = c.r[2].w[0];
        if (result) {
            // Original ELF PT_LOAD incl BSS ends 0xd27c6a. Never alias RAM,
            // runtime low memory, any guest thread stack, source/descriptor/records.
            if ((result & 15) || result < 0xd27c70 || !ram(result, bytes)) fatal("AT1 text allocator returned invalid span");
            for (auto &[id, v] : g_threads) {
                (void)id;
                if (v.stack_size && overlaps(result, bytes, v.stack, v.stack_size)) fatal("AT1 text heap overlaps thread stack");
            }
            if (overlaps(result, bytes, saved.r[29].w[0], kRamSize-saved.r[29].w[0])) fatal("AT1 text heap overlaps live caller stack");
            for (auto s : protected_spans) if (overlaps(result, bytes, s.address, s.size)) fatal("AT1 text heap aliases source identity");
        }
        const auto charged_budget = c.budget;
        c = saved; c.pc = continuation; c.budget = charged_budget;
        g_guest_calls.pop_back(); g_text_call = g_in_handler = false;
        if (!result) return refuse("AT1 guest heap exhausted (completed NULL allocation)");
        base = result; g_text_owned = true; return true;
    } catch (...) {
        // Fatal process path, never pretend EE/RAM rollback. Keep guard latched.
        halt("AT1 checked text heap failed; cold process restart required");
        throw;
    }
}

static bool recipe_pointer_focus(Cpu &c, std::uint32_t continuation,
                              std::uint32_t owner, int ordinal, int recipe_id, bool scrolling) {
    auto ram = [](std::uint32_t a, std::uint32_t n) {
        return a >= 0x100000 && a <= kRamSize && n <= kRamSize-a;
    };
    Thread *t=current();
    if (&c!=&g_cpu || std::this_thread::get_id()!=g_ee_thread || !t ||
        t->status!=kRun || t->wait!=kWaitNone || g_recipe_call || g_battle_call || g_text_call ||
        g_in_handler || !g_guest_calls.empty() || g_reschedule || !g_pending_alarms.empty() ||
        halted() || must_unwind() || (c.cop0[12]&7)!=1 || c.budget<192) return false;
    // Not a general guest-call API. Both source routes to this semantic getter
    // leave the native list getter return in RA and F in s1.
    const auto sp=c.r[29].w[0], g=owner+2416u, l=owner+2400u;
    if (continuation!=0x3132e8 || !owner || (owner&15) || !ram(owner,0x2f630) ||
        c.r[19].w[0]!=owner || c.r[17].w[0]!=owner+0x28000 || c.r[28].w[0]!=0xa7ea70 ||
        (c.r[31].w[0]!=0x313154 && c.r[31].w[0]!=0x3132e4) ||
        (sp&15) || sp<0xd27c90 || !ram(sp-32,80) ||
        (sp-32<owner+0x2f630 && owner<sp+48) ||
        (t->stack_size && (sp-32<t->stack || std::uint64_t(sp)+48>std::uint64_t(t->stack)+t->stack_size)) ||
        ld32(continuation)!=0x000f7840 || ld32(0x142f00)!=0x27bdffe0 ||
        ld32(0x11f31c)!=0x948d0404 || !has_code(0x142f00) || !has_code(0x11f31c)) return false;
    const int count=static_cast<std::int16_t>(ld16(l+21550));
    const int scroll=static_cast<std::int16_t>(ld16(g+1092));
    const int selected=static_cast<std::int16_t>(ld16(g+1088));
    const int mode=static_cast<std::int16_t>(ld16(l+4));
    if ((mode!=3 && mode!=4) || count<1 || count>566 || ordinal<0 || ordinal>=count ||
        scroll<0 || scroll>std::max(0,count-10) || (!scrolling && (ordinal<scroll || ordinal>=std::min(count,scroll+10))) ||
        (scrolling && ordinal!=selected-1 && ordinal!=selected+1) ||
        selected<scroll || selected>=std::min(count,scroll+10) || c.r[15].sd[0]!=selected ||
        ld32(g+12)!=10 || ld32(g+24)!=unsigned(count) || ld16(g+1082)!=count ||
        ld16(g+1084)!=1 || ld16(g+1086)!=0 || ld16(g+1090)!=std::min(count,10) ||
        ld32(g+2144)!=unsigned(scroll) || !(ld16(g+1094)&0x100) ||
        recipe_id<0 || recipe_id>=566 || ld16(l+20416+ordinal*2)!=recipe_id || !(ld8(g+58+ordinal)&1)) return false;
    auto fingerprint=[](unsigned a,unsigned n) {
        std::uint64_t h=14695981039346656037ull;
        for (unsigned i=0;i<n;++i) h=(h^ld8(a+i))*1099511628211ull;
        return h;
    };
    if (fingerprint(0x142f00,0x84)!=0x23744eb3295ad997ull ||
        fingerprint(0x11f31c,0xb4)!=0x5b50e20197d1ea9cull) return false;
    const int next_scroll=ordinal<scroll ? ordinal : (ordinal>=scroll+std::min(count,10) ? ordinal-std::min(count,10)+1 : scroll);
    const Cpu saved=c;
    const int identity=g_current, wait_id=t->wait_id;
    g_recipe_call=true;
    auto fatal=[&]() -> void {
        halt("AT1 recipe setter partial execution; cold restart required");
        throw std::runtime_error("AT1 checked recipe setter invariant failed");
    };
    try {
        c.r[4].sd[0]=g; c.r[5].sd[0]=ordinal;
        c.r[31].sd[0]=continuation; c.pc=0x142f00;
        // This two-function, ten-row call graph has no syscall/IO and no other
        // dependency. Reserve > its worst path: normal generated preempt stays
        // untouched, and the caller's time/budget is charged, never replenished.
        dispatch(c,0,0);
        if (halted() || c.pc!=continuation || c.budget<0 || c.budget>=saved.budget ||
            saved.budget-c.budget>192 || g_current!=identity || current()!=t ||
            t->status!=kRun || t->wait!=kWaitNone || t->wait_id!=wait_id ||
            c.r[29].w[0]!=sp || c.cop0[12]!=saved.cop0[12] ||
            ld16(g+1088)!=ordinal || ld16(g+1092)!=next_scroll || ld32(g+2144)!=unsigned(next_scroll)) fatal();
        for (int i=0;i<10;++i) if (ld8(g+48+i)!=(i==ordinal-next_scroll?0:255)) fatal();
        const auto budget=c.budget;
        c=saved; c.budget=budget; c.r[15].sd[0]=ordinal;
        g_recipe_call=false;
        return true;
    } catch (...) {
        // The original setter may already have written RAM: no pretend rollback.
        halt("AT1 checked recipe setter failed; cold restart required");
        throw;
    }
}
bool set_recipe_pointer_focus(Cpu &c,std::uint32_t pc,std::uint32_t owner,int ordinal,int id) {
    return recipe_pointer_focus(c,pc,owner,ordinal,id,false);
}
bool scroll_recipe_pointer_focus(Cpu &c,std::uint32_t pc,std::uint32_t owner,int ordinal,int id) {
    return recipe_pointer_focus(c,pc,owner,ordinal,id,true);
}

static bool items_pointer_focus(Cpu &c, std::uint32_t continuation,
                              std::uint32_t owner, int ordinal, int item_id, bool scrolling) {
    auto ram = [](std::uint32_t a, std::uint32_t n) {
        return a >= 0x100000 && a <= kRamSize && n <= kRamSize-a;
    };
    Thread *t=current();
    if (&c!=&g_cpu || std::this_thread::get_id()!=g_ee_thread || !t ||
        t->status!=kRun || t->wait!=kWaitNone || g_recipe_call || g_battle_call || g_text_call ||
        g_in_handler || !g_guest_calls.empty() || g_reschedule || !g_pending_alarms.empty() ||
        halted() || must_unwind() || (c.cop0[12]&7)!=1 || c.budget<192) return false;
    // Settled Items category branch only: original category getter in RA,
    // owner in s1, category object in s0, framework callback stack intact.
    const auto sp=c.r[29].w[0], g=owner+2704u, l=owner+2688u;
    if (continuation!=0x2c4ca8 || !owner || (owner&15) || !ram(owner,29472) ||
        c.r[17].w[0]!=owner || c.r[16].w[0]!=owner+1524 || c.r[28].w[0]!=0xa7ea70 ||
        (c.r[31].w[0]!=0x2c4ad0 || std::uint64_t(sp)+96!=owner ||
         ld32(sp+32)!=0x13cd18 || ld32(sp+80)!=0x2c54b0) ||
        (sp&15) || sp<0xd27c90 || !ram(sp-32,80) ||
        (sp-32<owner+29472 && owner<sp+48) ||
        (t->stack_size && (sp-32<t->stack || std::uint64_t(sp)+48>std::uint64_t(t->stack)+t->stack_size)) ||
        ld32(continuation)!=0x000f7840 || ld32(0x142f00)!=0x27bdffe0 ||
        ld32(0x11f31c)!=0x948d0404 || !has_code(0x142f00) || !has_code(0x11f31c)) return false;
    if(ld16(owner)!=0 || ld16(owner+2)!=0 || ld32(owner+1032)!=1 || ld32(owner+8)!=owner ||
       ld32(owner+20)!=0x2c48ec || ld32(owner+24)!=0x2c492c || ld32(owner+432)!=0x2c4aa4 ||
       ld32(owner+29432)>7 || ld16(owner+2556)!=ld32(owner+29432))return false;
    const int count=static_cast<std::int16_t>(ld16(l+21550));
    const int scroll=static_cast<std::int16_t>(ld16(g+1092));
    const int selected=static_cast<std::int16_t>(ld16(g+1088));
    const int mode=static_cast<std::int16_t>(ld16(l+4));
    if ((mode!=3 && mode!=4) || count<1 || count>566 || ordinal<0 || ordinal>=count ||
        scroll<0 || scroll>std::max(0,count-10) || (!scrolling && (ordinal<scroll || ordinal>=std::min(count,scroll+10))) ||
        (scrolling && ordinal!=selected-1 && ordinal!=selected+1) ||
        selected<scroll || selected>=std::min(count,scroll+10) || c.r[15].sd[0]!=selected ||
        ld32(g+12)!=10 || ld32(g+24)!=unsigned(count) || ld16(g+1082)!=count ||
        ld16(g+1084)!=1 || ld16(g+1086)!=0 || ld16(g+1090)!=std::min(count,10) ||
        ld32(g+2144)!=unsigned(scroll) || !(ld16(g+1094)&0x100) ||
        item_id<0 || item_id>=566 || ld16(l+20416+ordinal*2)!=item_id || !(ld8(g+58+ordinal)&1)) return false;
    auto fingerprint=[](unsigned a,unsigned n) {
        std::uint64_t h=14695981039346656037ull;
        for (unsigned i=0;i<n;++i) h=(h^ld8(a+i))*1099511628211ull;
        return h;
    };
    if (fingerprint(0x142f00,0x84)!=0x23744eb3295ad997ull ||
        fingerprint(0x11f31c,0xb4)!=0x5b50e20197d1ea9cull) return false;
    const int next_scroll=ordinal<scroll ? ordinal : (ordinal>=scroll+std::min(count,10) ? ordinal-std::min(count,10)+1 : scroll);
    const Cpu saved=c;
    const int identity=g_current, wait_id=t->wait_id;
    g_recipe_call=true;
    auto fatal=[&]() -> void {
        halt("AT1 Items setter partial execution; cold restart required");
        throw std::runtime_error("AT1 checked Items setter invariant failed");
    };
    try {
        c.r[4].sd[0]=g; c.r[5].sd[0]=ordinal;
        c.r[31].sd[0]=continuation; c.pc=0x142f00;
        // This two-function, ten-row call graph has no syscall/IO and no other
        // dependency. Reserve > its worst path: normal generated preempt stays
        // untouched, and the caller's time/budget is charged, never replenished.
        dispatch(c,0,0);
        if (halted() || c.pc!=continuation || c.budget<0 || c.budget>=saved.budget ||
            saved.budget-c.budget>192 || g_current!=identity || current()!=t ||
            t->status!=kRun || t->wait!=kWaitNone || t->wait_id!=wait_id ||
            c.r[29].w[0]!=sp || c.cop0[12]!=saved.cop0[12] ||
            ld16(g+1088)!=ordinal || ld16(g+1092)!=next_scroll || ld32(g+2144)!=unsigned(next_scroll)) fatal();
        for (int i=0;i<10;++i) if (ld8(g+48+i)!=(i==ordinal-next_scroll?0:255)) fatal();
        const auto budget=c.budget;
        c=saved; c.budget=budget; c.r[15].sd[0]=ordinal;
        g_recipe_call=false;
        return true;
    } catch (...) {
        // The original setter may already have written RAM: no pretend rollback.
        halt("AT1 checked Items setter failed; cold restart required");
        throw;
    }
}

bool set_items_pointer_focus(Cpu &c,std::uint32_t pc,std::uint32_t owner,int ordinal,int id) {
    return items_pointer_focus(c,pc,owner,ordinal,id,false);
}
bool scroll_items_pointer_focus(Cpu &c,std::uint32_t pc,std::uint32_t owner,int ordinal,int id) {
    return items_pointer_focus(c,pc,owner,ordinal,id,true);
}

bool set_shop_pointer_focus(Cpu &c, std::uint32_t continuation,
                              std::uint32_t owner, std::uint32_t framework_stack, int ordinal, int item_id, bool scrolling) {
    auto ram = [](std::uint32_t a, std::uint32_t n) {
        return a >= 0x100000 && a <= kRamSize && n <= kRamSize-a;
    };
    Thread *t=current();
    if (&c!=&g_cpu || std::this_thread::get_id()!=g_ee_thread || !t ||
        t->status!=kRun || t->wait!=kWaitNone || g_recipe_call || g_battle_call || g_text_call ||
        g_in_handler || !g_guest_calls.empty() || g_reschedule || !g_pending_alarms.empty() ||
        halted() || must_unwind() || (c.cop0[12]&7)!=1 || c.budget<192) return false;
    const auto sp=c.r[29].w[0],g=owner+2224u;
    if(!owner || (owner&15) || !ram(owner,73584) || c.r[4].w[0]!=owner ||
       c.r[16].w[0]!=owner || c.r[28].w[0]!=0xa7ea70 || c.r[31].w[0]!=0x13cd18 ||
       std::uint64_t(sp)+48!=framework_stack || (sp&15) || sp<0xd27c90 ||
       !ram(sp-32,80) || (sp-32<owner+73584 && owner<sp+48) ||
       (t->stack_size && (sp-32<t->stack || std::uint64_t(sp)+48>std::uint64_t(t->stack)+t->stack_size)))return false;
    const unsigned phase=ld16(owner);
    if((phase!=3 && phase!=10) || continuation!=(phase==3?0x2dc1f0u:0x2dcc9cu) ||
       ld32(continuation)!=0x27bdfff0 || ld16(owner+2)!=phase || (ld32(owner+4)&1) ||
       ld32(owner+8)!=owner || ld32(owner+12)!=0x2dbaf0 || ld32(owner+20)!=0x2dbba0 ||
       ld32(owner+24)!=0x2dbba8 || ld32(owner+432+phase*4)!=continuation ||
       !has_code(0x142f00)||!has_code(0x11f31c))return false;
    const int count=static_cast<std::int16_t>(ld16(g+68526));
    const int scroll=static_cast<std::int16_t>(ld16(g+1092));
    const int selected=static_cast<std::int16_t>(ld16(g+1088));
    if(count<1||count>566||ordinal<0||ordinal>=count||scroll<0||scroll>std::max(0,count-5)||
       selected<scroll||selected>=std::min(count,scroll+5)||
       (!scrolling&&(ordinal<scroll||ordinal>=std::min(count,scroll+5)))||
       (scrolling&&ordinal!=selected-1&&ordinal!=selected+1)||ld32(g)!=0x429510||
       ld32(g+12)!=5||ld32(g+24)!=unsigned(count)||ld16(g+1082)!=count||
       ld16(g+1084)!=1||ld16(g+1086)!=0||ld16(g+1090)!=std::min(count,5)||
       ld32(g+2144)!=unsigned(scroll)||!(ld16(g+1094)&0x100)||item_id<0||item_id>=566||
       ld16(owner+63376+ordinal*2)!=item_id||!(ld8(g+58+ordinal)&1))return false;
    auto fingerprint=[](unsigned a,unsigned n) {
        std::uint64_t h=14695981039346656037ull;
        for (unsigned i=0;i<n;++i) h=(h^ld8(a+i))*1099511628211ull;
        return h;
    };
    if (fingerprint(0x142f00,0x84)!=0x23744eb3295ad997ull ||
        fingerprint(0x11f31c,0xb4)!=0x5b50e20197d1ea9cull) return false;
    const int next_scroll=ordinal<scroll ? ordinal : (ordinal>=scroll+std::min(count,5) ? ordinal-std::min(count,5)+1 : scroll);
    const Cpu saved=c;
    const int identity=g_current, wait_id=t->wait_id;
    g_recipe_call=true;
    auto fatal=[&]() -> void {
        halt("AT1 Shop setter partial execution; cold restart required");
        throw std::runtime_error("AT1 checked Shop setter invariant failed");
    };
    try {
        c.r[4].sd[0]=g; c.r[5].sd[0]=ordinal;
        c.r[31].sd[0]=continuation; c.pc=0x142f00;
        // This two-function, five-row call graph has no syscall/IO and no other
        // dependency. Reserve > its worst path: normal generated preempt stays
        // untouched, and the caller's time/budget is charged, never replenished.
        dispatch(c,0,0);
        if (halted() || c.pc!=continuation || c.budget<0 || c.budget>=saved.budget ||
            saved.budget-c.budget>192 || g_current!=identity || current()!=t ||
            t->status!=kRun || t->wait!=kWaitNone || t->wait_id!=wait_id ||
            c.r[29].w[0]!=sp || c.cop0[12]!=saved.cop0[12] ||
            ld16(g+1088)!=ordinal || ld16(g+1092)!=next_scroll || ld32(g+2144)!=unsigned(next_scroll)) fatal();
        for (int i=0;i<5;++i) if (ld8(g+48+i)!=(i==ordinal-next_scroll?0:255)) fatal();
        const auto budget=c.budget;
        c=saved; c.budget=budget;
        g_recipe_call=false;
        return true;
    } catch (...) {
        // The original setter may already have written RAM: no pretend rollback.
        halt("AT1 checked Shop setter failed; cold restart required");
        throw;
    }
}

bool select_items_category(Cpu &c,std::uint32_t owner,int category) {
    auto ram=[](unsigned a,unsigned n){return a>=0x100000&&a<=kRamSize&&n<=kRamSize-a;};
    auto *t=current();
    if(&c!=&g_cpu||std::this_thread::get_id()!=g_ee_thread||!t||t->status!=kRun||t->wait!=kWaitNone||
       g_recipe_call||g_battle_call||g_text_call||g_in_handler||!g_guest_calls.empty()||g_reschedule||
       !g_pending_alarms.empty()||halted()||must_unwind()||(c.cop0[12]&7)!=1||c.budget<192)return false;
    const auto sp=c.r[29].w[0], object=owner+1524, selector=object+4;
    if(!owner||(owner&15)||!ram(owner,29472)||category<0||category>7||
       c.r[17].w[0]!=owner||c.r[16].w[0]!=object||c.r[4].w[0]!=object||c.r[28].w[0]!=0xa7ea70||
       c.r[31].w[0]!=0x2c4ad0||std::uint64_t(sp)+96!=owner||(sp&15)||!ram(sp,96)||
       ld32(sp+32)!=0x13cd18||ld32(sp+80)!=0x2c54b0||
       (t->stack_size&&(sp<t->stack||std::uint64_t(sp)+48>std::uint64_t(t->stack)+t->stack_size))||
       ld32(0x2c4ad0)!=0x8e2f72f8||!has_code(0x11efbc))return false;
    if(ld16(owner)||ld16(owner+2)||ld32(owner+1032)!=1||ld32(owner+8)!=owner||
       ld32(owner+20)!=0x2c48ec||ld32(owner+24)!=0x2c492c||ld32(owner+432)!=0x2c4aa4||ld32(object)!=0)return false;
    const int selected=static_cast<std::int16_t>(ld16(selector+1028));
    if(selected<0||selected>7||selected==category||c.r[2].sd[0]!=selected||ld32(owner+29432)!=unsigned(selected)||
       ld16(selector+1024)!=1||ld16(selector+1026)!=8||ld16(selector+1030)!=0||
       !(ld16(selector+1036)&0x100)||!(ld8(selector+category)&1))return false;
    std::uint64_t hash=14695981039346656037ull;
    for(unsigned a=0x11efbc;a<0x11f238;++a)hash=(hash^ld8(a))*1099511628211ull;
    if(hash!=0x08db822836cdaa01ull)return false;
    const Cpu saved=c;const int thread=g_current,wait=t->wait_id;
    g_recipe_call=true;
    try {
        c.r[4].sd[0]=selector;c.r[5].sd[0]=category-selected;c.r[6].sd[0]=0;c.r[7].sd[0]=0;
        c.r[31].sd[0]=0x2c4ad0;c.pc=0x11efbc;
        dispatch(c,0,0);
        if(halted()||c.pc!=0x2c4ad0||c.budget<0||c.budget>=saved.budget||saved.budget-c.budget>192||
           g_current!=thread||current()!=t||t->status!=kRun||t->wait!=kWaitNone||t->wait_id!=wait||
           c.r[29].w[0]!=sp||c.cop0[12]!=saved.cop0[12]||ld16(selector+1028)!=category||ld16(selector+1030)!=0) {
            halt("AT1 category selector partial execution; cold restart required");
            throw std::runtime_error("AT1 checked category selector invariant failed");
        }
        const auto budget=c.budget;c=saved;c.budget=budget;c.r[2].sd[0]=category;
        g_recipe_call=false;return true;
    } catch(...) {halt("AT1 category selector failed; cold restart required");throw;}
}

bool select_items_confirmation(Cpu &c,std::uint32_t owner,int choice) {
    auto ram=[](unsigned a,unsigned n){return a>=0x100000&&a<=kRamSize&&n<=kRamSize-a;};
    auto *t=current();
    if(&c!=&g_cpu||std::this_thread::get_id()!=g_ee_thread||!t||t->status!=kRun||t->wait!=kWaitNone||
       g_recipe_call||g_battle_call||g_text_call||g_in_handler||!g_guest_calls.empty()||g_reschedule||
       !g_pending_alarms.empty()||halted()||must_unwind()||(c.cop0[12]&7)!=1||c.budget<192)return false;
    const auto sp=c.r[29].w[0], object=owner+28224, selector=object+28;
    if(!owner||(owner&15)||!ram(owner,29472)||choice<0||choice>1||
       c.r[16].w[0]!=owner||c.r[4].w[0]!=object||c.r[28].w[0]!=0xa7ea70||
       c.r[31].w[0]!=0x2c5224||std::uint64_t(sp)+176!=owner||(sp&15)||!ram(sp,176)||
       ld32(sp+16)!=0x13cd18||(ld32(sp+64)!=0x2c4f90&&ld32(sp+64)!=0x2c5010)||ld32(sp+112)!=0x13cd18||ld32(sp+160)!=0x2c54b0||
       (t->stack_size&&(sp<t->stack||std::uint64_t(sp)+48>std::uint64_t(t->stack)+t->stack_size))||
       ld32(0x2bec40)!=0x27bdfff0||!has_code(0x11efbc))return false;
    if(ld16(owner)!=1||ld16(owner+2)!=1||ld32(owner+1032)!=2||ld16(owner+834)!=0||ld32(owner+8)!=owner||
       ld32(owner+20)!=0x2c48ec||ld32(owner+24)!=0x2c492c||ld32(owner+36)!=0x2c514c||ld32(owner+436)!=0x2c5204||
       ld32(object)!=0x417c30||ld32(object+12)!=2||ld8(object+1070)!=128||ld32(object+1076)!=0x3f800000)return false;
    const int selected=static_cast<std::int16_t>(ld16(selector+1030));
    if(selected<0||selected>1||ld16(selector+1024)!=2||ld16(selector+1026)!=1||ld16(selector+1028)!=0||
       !(ld16(selector+1036)&0x100)||!(ld8(selector+choice)&1))return false;
    std::uint64_t hash=14695981039346656037ull;
    for(unsigned a=0x11efbc;a<0x11f238;++a)hash=(hash^ld8(a))*1099511628211ull;
    if(hash!=0x08db822836cdaa01ull)return false;
    if(choice==selected)return true;
    const Cpu saved=c;const int thread=g_current,wait=t->wait_id;
    g_recipe_call=true;
    try {
        c.r[4].sd[0]=selector;c.r[5].sd[0]=0;c.r[6].sd[0]=choice-selected;c.r[7].sd[0]=0;
        c.r[31].sd[0]=0x2c5224;c.pc=0x11efbc;
        dispatch(c,0,0);
        if(halted()||c.pc!=0x2c5224||c.budget<0||c.budget>=saved.budget||saved.budget-c.budget>192||
           g_current!=thread||current()!=t||t->status!=kRun||t->wait!=kWaitNone||t->wait_id!=wait||
           c.r[29].w[0]!=sp||c.cop0[12]!=saved.cop0[12]||ld16(selector+1030)!=choice||ld16(selector+1028)!=0) {
            halt("AT1 confirmation selector partial execution; cold restart required");
            throw std::runtime_error("AT1 checked confirmation selector invariant failed");
        }
        const auto budget=c.budget;c=saved;c.budget=budget;
        g_recipe_call=false;return true;
    } catch(...) {halt("AT1 confirmation selector failed; cold restart required");throw;}
}

bool select_shop_confirmation(Cpu &c,std::uint32_t owner,std::uint32_t framework_stack,int choice) {
    auto ram=[](unsigned a,unsigned n){return a>=0x100000&&a<=kRamSize&&n<=kRamSize-a;};
    auto *t=current();
    if(&c!=&g_cpu||std::this_thread::get_id()!=g_ee_thread||!t||t->status!=kRun||t->wait!=kWaitNone||
       g_recipe_call||g_battle_call||g_text_call||g_in_handler||!g_guest_calls.empty()||g_reschedule||
       !g_pending_alarms.empty()||halted()||must_unwind()||(c.cop0[12]&7)!=1||c.budget<192)return false;
    const auto sp=c.r[29].w[0], object=owner+1048, selector=object+28;
    const auto phase=ram(owner,73584)?ld16(owner):0u;
    const unsigned continuation=phase==1?0x2dbfe8u:phase==7?0x2dc788u:phase==14?0x2dd13cu:0u;
    if(!continuation||!owner||(owner&15)||!ram(owner,73584)||choice<0||choice>1||
       c.r[16].w[0]!=owner||c.r[4].w[0]!=object||c.r[28].w[0]!=0xa7ea70||
       c.r[31].w[0]!=continuation||std::uint64_t(sp)+64!=framework_stack||(sp&15)||sp<0xd27c90||!ram(sp,64)||
       ld32(sp+8)!=0x13cd18||
       (t->stack_size&&(sp<t->stack||std::uint64_t(sp)+64>std::uint64_t(t->stack)+t->stack_size))||
       ld32(0x2bec40)!=0x27bdfff0||!has_code(0x11efbc))return false;
    if(ld16(owner+2)!=phase||(ld32(owner+4)&1)||ld32(owner+8)!=owner||
       ld32(owner+20)!=0x2dbba0||ld32(owner+24)!=0x2dbba8||ld32(owner+28)!=17||
       ld32(owner+432+phase*4)!=(phase==1?0x2dbfd0u:phase==7?0x2dc770u:0x2dd124u)||
       ld32(object)!=0x417c30||ld32(object+12)!=2||ld8(object+1070)!=128||ld32(object+1076)!=0x3f800000)return false;
    const int selected=static_cast<std::int16_t>(ld16(selector+1030));
    if(selected<0||selected>1||ld16(selector+1024)!=2||ld16(selector+1026)!=1||ld16(selector+1028)!=0||
       !(ld16(selector+1036)&0x100)||!(ld8(selector+choice)&1))return false;
    std::uint64_t hash=14695981039346656037ull;
    for(unsigned a=0x11efbc;a<0x11f238;++a)hash=(hash^ld8(a))*1099511628211ull;
    if(hash!=0x08db822836cdaa01ull)return false;
    if(choice==selected)return true;
    const Cpu saved=c;const int thread=g_current,wait=t->wait_id;
    g_recipe_call=true;
    try {
        c.r[4].sd[0]=selector;c.r[5].sd[0]=0;c.r[6].sd[0]=choice-selected;c.r[7].sd[0]=0;
        c.r[31].sd[0]=continuation;c.pc=0x11efbc;
        dispatch(c,0,0);
        if(halted()||c.pc!=continuation||c.budget<0||c.budget>=saved.budget||saved.budget-c.budget>192||
           g_current!=thread||current()!=t||t->status!=kRun||t->wait!=kWaitNone||t->wait_id!=wait||
           c.r[29].w[0]!=sp||c.cop0[12]!=saved.cop0[12]||ld16(selector+1030)!=choice||ld16(selector+1028)!=0) {
            halt("AT1 Shop confirmation selector partial execution; cold restart required");
            throw std::runtime_error("AT1 checked Shop confirmation selector invariant failed");
        }
        const auto budget=c.budget;c=saved;c.budget=budget;
        g_recipe_call=false;return true;
    } catch(...) {halt("AT1 Shop confirmation selector failed; cold restart required");throw;}
}

bool select_items_target(Cpu &c,std::uint32_t owner,std::uint32_t parent,int choice) {
    auto ram=[](unsigned a,unsigned n){return a>=0x100000&&a<=kRamSize&&n<=kRamSize-a;};
    auto *t=current();
    if(&c!=&g_cpu||std::this_thread::get_id()!=g_ee_thread||!t||t->status!=kRun||t->wait!=kWaitNone||
       g_recipe_call||g_battle_call||g_text_call||g_in_handler||!g_guest_calls.empty()||g_reschedule||
       !g_pending_alarms.empty()||halted()||must_unwind()||(c.cop0[12]&7)!=1||c.budget<256)return false;
    const auto sp=c.r[29].w[0],object=owner+1584,selector=object+42912;
    if(!owner||(owner&15)||!ram(owner,54976)||!ram(parent,29472)||std::uint64_t(owner)+55072!=parent||choice<0||choice>=8||
       c.r[17].w[0]!=owner||c.r[16].w[0]!=object||c.r[4].w[0]!=object||c.r[28].w[0]!=0xa7ea70||
       c.r[31].w[0]!=0x328070||std::uint64_t(sp)+80!=owner||(sp&15)||!ram(sp,80)||
       ld32(sp+16)!=0x13cd18||ld32(sp+64)!=0x328620||ld32(owner+54960)!=0x2c4f80||
       (t->stack_size&&(sp<t->stack||std::uint64_t(sp)+80>std::uint64_t(t->stack)+t->stack_size))||
       ld32(0x2c20cc)!=0x27bdffe0||!has_code(0x11efbc))return false;
    if(ld16(owner)!=0||ld16(owner+2)!=0||ld32(owner+1032)!=1||ld32(owner+8)!=owner||
       ld32(owner+20)!=0x327cdc||ld32(owner+24)!=0x327cfc||ld32(owner+32)!=0x327f84||ld32(owner+432)!=0x328050||
       ld16(parent)!=0||ld16(parent+2)!=0||ld32(parent+1032)!=1||ld32(parent+8)!=parent||
       ld32(parent+20)!=0x2c48ec||ld32(parent+24)!=0x2c492c||ld32(owner+54924)!=ld32(parent+29436)||
       ld16(object)!=0||ld16(object+16)!=0||ld16(object+42896)!=8||!(ld8(object+51456)&1))return false;
    const int x=static_cast<std::int16_t>(ld16(selector+1028)),y=static_cast<std::int16_t>(ld16(selector+1030));
    const int card=(choice%2)*4+choice/2;const auto actor=object+16+card*5360;
    if(x<0||x>=2||y<0||y>=4||ld16(selector+1024)!=4||ld16(selector+1026)!=2||
       !(ld16(selector+1036)&0x100)||(ld16(selector+1038)&0xc040)||!(ld8(selector+choice)&1)||
       static_cast<std::int16_t>(ld16(actor+112))<0||!ld8(actor+13)||ld8(actor+40)!=128)return false;
    const int selected=y*2+x;
    std::uint64_t hash=14695981039346656037ull;
    for(unsigned a=0x11efbc;a<0x11f238;++a)hash=(hash^ld8(a))*1099511628211ull;
    if(hash!=0x08db822836cdaa01ull)return false;
    if(choice==selected)return true;
    const Cpu saved=c;const int thread=g_current,wait=t->wait_id;
    g_recipe_call=true;
    try {
        c.r[4].sd[0]=selector;c.r[5].sd[0]=choice%2-x;c.r[6].sd[0]=choice/2-y;c.r[7].sd[0]=0;
        c.r[31].sd[0]=0x328070;c.pc=0x11efbc;
        dispatch(c,0,0);
        if(halted()||c.pc!=0x328070||c.budget<0||c.budget>=saved.budget||saved.budget-c.budget>256||
           g_current!=thread||current()!=t||t->status!=kRun||t->wait!=kWaitNone||t->wait_id!=wait||
           c.r[29].w[0]!=sp||c.cop0[12]!=saved.cop0[12]||ld16(selector+1030)!=choice/2||ld16(selector+1028)!=choice%2) {
            halt("AT1 target selector partial execution; cold restart required");
            throw std::runtime_error("AT1 checked target selector invariant failed");
        }
        const auto budget=c.budget;c=saved;c.budget=budget;
        g_recipe_call=false;return true;
    } catch(...) {halt("AT1 target selector failed; cold restart required");throw;}
}

bool set_battle_pointer_focus(Cpu &c, std::uint32_t continuation,
                              std::uint32_t ring, int ordinal) {
    auto ram=[](std::uint32_t a,std::uint32_t n) {
        return a>=0x100000 && a<=kRamSize && n<=kRamSize-a;
    };
    Thread *t=current();
    if (&c!=&g_cpu || std::this_thread::get_id()!=g_ee_thread || !t ||
        t->status!=kRun || t->wait!=kWaitNone || g_battle_call || g_recipe_call || g_text_call ||
        g_in_handler || !g_guest_calls.empty() || g_reschedule || !g_pending_alarms.empty() ||
        halted() || must_unwind() || (c.cop0[12]&7)!=1 || c.budget<battle_pointer_setter_budget) return false;
    const auto owner=ld32(0x863dd0), sp=c.r[29].w[0];
    if (continuation!=0x2b9df4 || !owner || (owner&15) || !ram(owner,0x1b2ba0) ||
        ring!=owner+0xc4e80 || c.r[16].w[0]!=ring || c.r[18].w[0]!=owner ||
        c.r[28].w[0]!=0xa7ea70 || (sp&15) || sp<0xd27c90 || !ram(sp-192,320) ||
        (sp-192<owner+0x1b2ba0 && owner<sp+128) ||
        (t->stack_size && (sp-192<t->stack || std::uint64_t(sp)+128>std::uint64_t(t->stack)+t->stack_size)) ||
        ld32(sp+16)!=0x1d0704 || ld32(sp+64)!=0x1cf874 || ld32(sp+120)!=0x1e1214 ||
        ld32(continuation)!=0x0c047a0c || ld32(0x2baa74)!=0x27bdfff0) return false;
    const int count=static_cast<std::int32_t>(ld32(ring+1440));
    const int selected=static_cast<std::int16_t>(ld16(ring+1068));
    if (count<1 || count>10 || ordinal<0 || ordinal>=count || selected<0 || selected>=count ||
        ld16(ring+1064)!=1 || ld16(ring+1066)!=count || ld16(ring+1070)!=0 ||
        (ld16(ring+1076)&0x300)!=0x300 || ld16(ring)!=0 || ld16(ring+2)!=0 ||
        ld16(ring+8)!=100 || ld16(ring+10)!=100 || ld8(ring+12)!=128 || ld8(ring+13)!=1 ||
        ld32(ring+1464)!=ld32(ring+1468) || ld32(ring+1516)!=128 ||
        ld8(ring+40+ordinal)!=3 || ld8(ring+1144+32*ordinal)!=3 || at1_battle_pointer::pad_activity(ld32(0xadea30),ld32(0xadea28))) return false;
    const auto turn=ld32(owner+0xcd224);
    std::uint32_t actor=0;
    for (unsigned slot=0;slot<23;++slot) {
        const auto a=owner+0xdfee0+35904*slot;
        if (ld8(a+35817) && ld32(a+36)==turn) {
            if (actor || ld32(a+32)!=0) return false;
            actor=a;
        }
    }
    const auto id=ld16(ring+1444+2*ordinal);
    if (!actor || id>9) return false;
    const auto source=0x4a3468u+96u*id;
    auto same_command=[&] {
        return ld32(owner+0xcd224)==turn && ld8(actor+35817) && ld32(actor+36)==turn &&
            ld32(actor+32)==0 && ld8(actor+588+id) && ld8(actor+578+id) &&
            ld16(ring+1444+2*ordinal)==id && ld32(ring+1136+32*ordinal)==source &&
            ld32(0x8909b0+4*id)==source && ld32(0x88e590+4*id)==id &&
            ld8(ring+40+ordinal)==3 && ld8(ring+1144+32*ordinal)==3;
    };
    if (!same_command()) return false;
    auto fingerprint=[](unsigned a,unsigned n) {
        std::uint64_t h=14695981039346656037ull;
        for (unsigned i=0;i<n;++i) h=(h^ld8(a+i))*1099511628211ull;
        return h;
    };
    struct Code { unsigned address,size; std::uint64_t hash; };
    constexpr Code code[]={
        {0x2baa74,0x34,0x7efbde2726df7918ull},{0x2b9c0c,0x174,0xac4de0b09ab29972ull},
        {0x2ba9e4,0x58,0xa70e58baa6ca8bbaull},{0x11f3d0,0x2c,0x3a9be992f01d4d82ull},
        {0x11f3fc,0x24,0x4631886258d1c0c6ull},{0x11f420,0x120,0x5ce7ad6858f6fe54ull},
        {0x341f68,0x28,0x20267b9a1b49ff56ull},{0x341f90,0x78,0x4a8dd9dd4615a55dull},
        {0x342158,0xa8,0x116375f60e648245ull}};
    for (auto s:code) if (!has_code(s.address) || fingerprint(s.address,s.size)!=s.hash) return false;
    const Cpu saved=c;
    const int identity=g_current, wait_id=t->wait_id;
    g_battle_call=true;
    auto fatal=[&]() -> void {
        halt("AT1 battle setter partial execution; cold restart required");
        throw std::runtime_error("AT1 checked battle setter invariant failed");
    };
    try {
        c.r[4].sd[0]=ring; c.r[5].sd[0]=ordinal;
        c.r[31].sd[0]=continuation; c.pc=0x2baa74;
        // Original closure only. Budget proof for count<=10 (including clear):
        // selector init <=7219+7*N; setter13, rebuild fixed46, phase<=24;
        // per item flag9 + layout38 + identity10 + rotate<=98.
        // <=7302+162*N<=8922 < reserve9216. Deepest stack:16+128+16+32.
        // Keep ordinary generated safepoints; NEVER refill or mask interrupts.
        dispatch(c,0,0);
        if (halted() || c.pc!=continuation || c.budget<0 || c.budget>=saved.budget ||
            saved.budget-c.budget>battle_pointer_setter_budget ||
            g_current!=identity || current()!=t || t->status!=kRun || t->wait!=kWaitNone ||
            t->wait_id!=wait_id || must_unwind() || c.r[29].w[0]!=sp || c.cop0[12]!=saved.cop0[12] ||
            ld32(0x863dd0)!=owner || ld32(ring+1440)!=unsigned(count) ||
            ld16(ring+1068)!=ordinal || ld32(ring+1464)!=ld32(ring+1468) || !same_command()) fatal();
        for (int i=0;i<count;++i) if (ld8(ring+40+i)!=ld8(ring+1144+32*i)) fatal();
        const auto budget=c.budget;
        c=saved; c.budget=budget; g_battle_call=false;
        return true;
    } catch (...) {
        // Partial original RAM effects cannot be rolled back or called success.
        // Leave the real trap/CPU continuation intact; restart is required.
        halt("AT1 checked battle setter failed; cold restart required");
        throw;
    }
}

bool set_battle_target_pointer_focus(Cpu &c, std::uint32_t continuation,
                                     std::uint32_t target, int target_id) {
    auto ram=[](std::uint32_t a,std::uint32_t n) {
        return a>=0x100000 && a<=kRamSize && n<=kRamSize-a;
    };
    Thread *t=current();
    if (&c!=&g_cpu || std::this_thread::get_id()!=g_ee_thread || !t ||
        t->id!=g_current || t->status!=kRun || t->wait!=kWaitNone ||
        g_battle_call || g_recipe_call || g_text_call || g_in_handler ||
        !g_guest_calls.empty() || g_reschedule || !g_pending_alarms.empty() ||
        halted() || (c.pc&kUnwind) || must_unwind() || hw::intc_pending() || hw::dmac_pending() ||
        (c.cop0[12]&7)!=1 || c.budget<battle_target_pointer_setter_budget) return false;
    const auto owner=ld32(0x863dd0), sp=c.r[29].w[0];
    if (continuation!=0x1e2704 || !owner || (owner&15) || !ram(owner,0x1b2ba0) ||
        target!=owner+0xcce70 || c.r[4].w[0]!=target || c.r[20].w[0]!=owner ||
        c.r[31].w[0]!=0x1d14f8 || c.r[28].w[0]!=0xa7ea70 ||
        (sp&15) || sp<0xd27c90 || !ram(sp-16,112) ||
        (sp-16<owner+0x1b2ba0 && owner<sp+96) ||
        !t->stack_size || !ram(t->stack,t->stack_size) || sp-16<t->stack ||
        std::uint64_t(sp)+96>std::uint64_t(t->stack)+t->stack_size ||
        ld32(sp+40)!=0x1cf874 || ld32(sp+88)!=0x1d12d8 ||
        ld32(continuation)!=0x27bdfff0 || !has_code(continuation) || !has_code(0x1e268c) ||
        at1_battle_pointer::pad_activity(ld32(0xadea30),ld32(0xadea28))) return false;
    auto s16=[](unsigned a) { return static_cast<std::int16_t>(ld16(a)); };
    const int count=s16(target+84), selected=s16(target), horizontal=s16(target+2);
    if (count<1 || count>8 || s16(target+86)!=count || selected<0 || selected>=count ||
        horizontal<0 || horizontal>=count || target_id<0 || target_id>32767 ||
        ld16(target+104) || ld16(owner+0x1a8000+6340) || ld16(owner+0x1a8000+6342)) return false;
    // Resolve actual IDs, never actor-slot ordinals. Duplicate live IDs are not
    // a unique owner, even if one of the duplicates belongs to the other side.
    auto actor_for=[&](std::uint32_t id) {
        unsigned result=0;
        for (unsigned slot=0;slot<23;++slot) {
            const auto a=owner+0xdfee0+35904*slot;
            if (ld8(a+35817) && ld32(a+36)==id) {
                if (result) return 0u;
                result=a;
            }
        }
        return result;
    };
    const auto turn=ld32(owner+0xcd224), actor=actor_for(turn);
    if (!actor || ld32(actor+32)!=0 || ld16(actor+598) || ld16(actor+606)) return false;
    std::array<int,8> ids{}, horizontal_ids{};
    int ordinal=-1, horizontal_ordinal=-1;
    for (int i=0;i<count;++i) {
        ids[i]=s16(target+4+2*i); horizontal_ids[i]=s16(target+44+2*i);
        if (ids[i]<0) return false;
        const auto a=actor_for(static_cast<unsigned>(ids[i]));
        if (!a || ld32(a+32)!=1 || !ld8(a+8) || !ld8(a+35792) ||
            !ld8(a+35793) || ld8(a+35815)) return false;
        for (int j=0;j<i;++j)
            if (ids[i]==ids[j] || horizontal_ids[i]==horizontal_ids[j]) return false;
        if (ids[i]==target_id) ordinal=i;
        if (horizontal_ids[i]==target_id) horizontal_ordinal=i;
    }
    for (int i=0;i<count;++i)
        if (std::find(ids.begin(),ids.begin()+count,horizontal_ids[i])==ids.begin()+count) return false;
    if (ordinal<0 || horizontal_ordinal<0 || ids[selected]!=horizontal_ids[horizontal]) return false;
    std::uint64_t hash=14695981039346656037ull;
    for (unsigned a=0x1e268c;a<0x1e2704;++a) hash=(hash^ld8(a))*1099511628211ull;
    // Full 120-byte original ELF leaf, not just its entry opcode. No stack or
    // nested calls; at most 8+8 list entries, <=246 generated budget units.
    if (hash!=0xc57c554724c91081ull) return false;
    std::array<std::uint8_t,104> list_bytes{};
    for (unsigned i=0;i<list_bytes.size();++i) list_bytes[i]=ld8(target+4+i);
    auto actors=[&]() {
        std::array<std::array<unsigned,9>,23> result{};
        for (unsigned slot=0;slot<23;++slot) {
            const auto a=owner+0xdfee0+35904*slot;
            result[slot]={ld32(a+32),ld32(a+36),ld8(a+35817),ld8(a+8),
                          ld8(a+35792),ld8(a+35793),ld8(a+35815),ld16(a+598),ld16(a+606)};
        }
        return result;
    };
    const auto actor_bytes=actors();
    const Cpu saved=c;
    const int identity=g_current, wait_id=t->wait_id;
    const auto stack=t->stack, stack_size=t->stack_size;
    g_battle_call=true;
    auto fatal=[&]() -> void {
        halt("AT1 battle target setter partial execution; cold restart required");
        throw std::runtime_error("AT1 checked battle target setter invariant failed");
    };
    try {
        c.r[4].sd[0]=target; c.r[5].sd[0]=target_id;
        c.r[31].sd[0]=continuation; c.pc=0x1e268c;
        // The real dispatcher reaches unit_0038 entry319. Keep ordinary AOT
        // safepoints, original COP0 and the caller's reserve: no refill/pumping.
        dispatch(c,0,0);
        if (halted() || c.pc!=continuation || c.budget<0 || c.budget>=saved.budget ||
            saved.budget-c.budget>battle_target_pointer_setter_budget ||
            g_current!=identity || current()!=t || t->id!=identity || t->status!=kRun ||
            t->wait!=kWaitNone || t->wait_id!=wait_id || t->stack!=stack || t->stack_size!=stack_size ||
            !g_battle_call || g_recipe_call || g_text_call || g_in_handler || !g_guest_calls.empty() ||
            must_unwind() || hw::intc_pending() || hw::dmac_pending() ||
            c.r[29].w[0]!=sp || std::memcmp(c.cop0,saved.cop0,sizeof c.cop0) ||
            c.r[28].w[0]!=0xa7ea70 || c.r[20].w[0]!=owner || c.r[4].w[0]!=target ||
            c.r[31].w[0]!=continuation || ld32(sp+40)!=0x1cf874 || ld32(sp+88)!=0x1d12d8 ||
            ld32(0x863dd0)!=owner || ld32(owner+0xcd224)!=turn || actors()!=actor_bytes ||
            ld16(owner+0x1a8000+6340) || ld16(owner+0x1a8000+6342) ||
            s16(target)!=ordinal || s16(target+2)!=horizontal_ordinal ||
            s16(target+4+2*ordinal)!=target_id || s16(target+44+2*horizontal_ordinal)!=target_id ||
            at1_battle_pointer::pad_activity(ld32(0xadea30),ld32(0xadea28))) fatal();
        for (unsigned i=0;i<list_bytes.size();++i) if (ld8(target+4+i)!=list_bytes[i]) fatal();
        const auto budget=c.budget;
        c=saved; c.budget=budget; g_battle_call=false;
        return true;
    } catch (...) {
        // Native ordinals MAY already be written. Never restore RAM or forge
        // completion; retain the actual CPU/trap and the latched battle guard.
        halt("AT1 checked battle target setter failed; cold restart required");
        throw;
    }
}

void reset() {
    if (g_battle_call) throw std::runtime_error("AT1 battle setter incomplete; cold restart required");
    if (g_recipe_call) throw std::runtime_error("AT1 recipe setter incomplete; cold restart required");
    if (g_text_call || g_text_owned) throw std::runtime_error("AT1 text heap requires process cold boot before kernel reset");
    renew_machine_incarnation();
    g_threads.clear();
    g_semas.clear();
    index_semas();
    g_intc_handlers.clear();
    g_dmac_handlers.clear();
    g_alarms.clear();
    g_current = 0;
    g_next_handler = 1;
    g_in_handler = g_reschedule = false;
    g_pending_alarms.clear();
    g_pace.have_last = false;
    g_pace.film_until = 0;
    g_pace_decoded = ipu::decode_commands();
    g_pace_until = 0;
    g_pace_thread = 0;
    g_pace_held = 0;
    // The console's setup word (the layout of ps2sdk's ConfigParam): screen type in bits 1-2 (2 is 16:9), "the system language is not
    // Japanese" in bit 4, version in bits 13-15 (2 is a console that knows the Japanese flag), language in bits 16-20. A game that
    // picks its text from it shows Japanese when it is 0 (Silent Hill 2 does, on its US disc). PS2_LANGUAGE=<n> picks another one (1 English,
    // 2 French, 3 Spanish, 4 German, 5 Italian, 6 Dutch, 7 Portuguese). It stays 0 by default: with English God of War II takes another way
    // at the start (an unhandled syscall 0x6F), so the default is not changed until that is understood.
    // --language (g_options.language) wins over the environment value.
    unsigned language = g_options.language & 31u;
    if (const char *text = std::getenv("PS2_LANGUAGE"); text && !language) language = static_cast<unsigned>(std::strtoul(text, nullptr, 10)) & 31u;
    g_osd_config = (g_options.widescreen ? 2u << 1 : 0u) | (language ? (1u << 4) | (2u << 13) | (language << 16) : 0u);
    std::memset(g_ram + kSyscallTable, 0, 0x400);
}

std::uint32_t g_boot_argc = 0, g_boot_argv = 0;

void start_main_thread(std::uint32_t entry, std::uint32_t gp, std::uint32_t argc, std::uint32_t argv) {
    g_ee_thread = {}; // boot may precede run() on a different host thread
    g_boot_argc = argc;
    g_boot_argv = argv;
    Thread t;
    t.id = 1;
    t.status = kRun;
    renew_thread_incarnation(t.id);
    t.entry = entry;
    t.gp = gp;
    g_threads[t.id] = t;
    g_current = t.id;
    Cpu &c = g_cpu;
    std::memset(&c, 0, sizeof c);
    c.vu0.vf[0].w[3] = 0x3F800000u;
    c.pc = entry;
    c.r[4].sd[0] = static_cast<std::int32_t>(argc);
    c.r[5].sd[0] = static_cast<std::int32_t>(argv);
    c.cop0[12] = 0x70010C01u;
    c.cop0[15] = 0x2E20u;
}

bool must_unwind() {
    // Checked heap calls yield at EVERY generated budget safepoint, including
    // inside the handler shield, so the bounded outer loop owns completion.
    if (g_text_call) return true;
    if (g_in_handler) return false;
    if (g_reschedule || !g_pending_alarms.empty()) return true;
    return interrupts_enabled() && (hw::intc_pending() || hw::dmac_pending());
}

bool in_handler() { return g_in_handler; }
bool interruptible() { return interrupts_enabled() && !g_in_handler; }
int current_thread() { return g_current; }
Incarnation current_incarnation() noexcept {
    if (g_in_handler || g_current<=0 || g_current>=static_cast<int>(g_thread_incarnations.size())) return {};
    return {g_machine_incarnation,g_thread_incarnations[g_current]};
}

// A hold of the picture pace is due: hold the thread it is for, at this safe point, until the refresh in g_pace_until.
static void pace_serve(Cpu &c) {
    if (frame_count() >= g_pace_until) {  // that refresh has come already: nothing to hold
        g_pace_until = 0;
        return;
    }
    if (g_pace_thread < 0) {  // the picture was shown by an interrupt handler: the thread that runs after it is held
        if (g_reschedule || c.pc == kIdle) reschedule(c);
        if (!g_current) return;  // none runs yet: the first one that does
        g_pace_thread = g_current;
    }
    Thread *t = current();
    if (!t || t->id != g_pace_thread || t->status != kRun || c.pc == kIdle) return;  // held when it runs again, or let go at that refresh
    const std::uint64_t until = g_pace_until;
    g_pace_until = 0;
    ++g_pace_held;
    ++g_pace_count.holds;
    block_current(c, kWaitPace, static_cast<int>(until));
}

// At a vertical blank: threads held until this refresh go on. Their registers are untouched (they were stopped between two
// instructions, not in a system call).
static void pace_release() {
    const std::uint64_t frame = frame_count();
    int left = 0;
    for (auto &[id, t] : g_threads) {
        if (t.wait != kWaitPace) continue;
        if (static_cast<std::uint64_t>(static_cast<std::uint32_t>(t.wait_id)) > frame) {
            ++left;
            continue;
        }
        t.wait = kWaitNone;
        if (t.status == kWaitSuspend) t.status = kSuspend;
        else make_ready(t);
    }
    g_pace_held = left;
}

void service(Cpu &c) {
    // system::run calls service(real CPU) before its first dispatch. Pin that
    // actual EE owner, not the caller of boot/start_main_thread (UI may differ).
    if (&c == &g_cpu) {
        if (g_ee_thread == std::thread::id{}) g_ee_thread = std::this_thread::get_id();
        else if (g_ee_thread != std::this_thread::get_id()) {
            if (g_text_owned || g_text_call) { halt("AT1 text EE owner changed"); throw std::runtime_error("AT1 text EE owner changed"); }
            // Keep the first owner pinned: checked allocation will refuse a
            // different thread, without changing disabled-game scheduling.
        }
    }
    if (g_in_handler) return;
    run_alarms(c);
    if (interrupts_enabled()) {
        for (unsigned guard = 0; guard < 16; ++guard) {
            const std::uint32_t pending = hw::intc_pending();
            const std::uint32_t dmac = hw::dmac_pending();
            if (!pending && !dmac) break;
            if (dmac) run_dmac(c, static_cast<unsigned>(std::countr_zero(dmac)));
            else run_intc(c, static_cast<unsigned>(std::countr_zero(pending)));
        }
    }
    // Threads start with kIdle as their return address, and the idle loop is the only other way to get
    // there with no thread current. A thread that is still current and running at kIdle has returned from
    // its entry function, which on the console is ExitThread.
    if (c.pc == kIdle) {
        const Thread *t = current();
        if (t && (t->status == kRun || t->status == kSuspend)) exit_current(c, false);
    }
    if (g_pace_until) [[unlikely]] pace_serve(c);
    if (g_reschedule || c.pc == kIdle) reschedule(c);
    c.pc &= ~kUnwind;
}

// Adapted from exoteric33/ps2-native-recomp 82b8f2f8 (MIT; see upstream/runtime/LICENSE).
// Interrupts that are pending when the program turns interrupts back on (EI, or MTC0 to Status) are taken right there on the
// console, before the next instruction. The usual place to take them here is the next preemption point (a backward branch once
// the slice is used up), which can be many instructions later. A driver that unmasks a channel inside DI ... EI and then reads
// the state its handler keeps sees it from before the handler ran: GTA Vice City's DMA queue kick calls EnableDmac(1) while a
// transfer that ended under the mask still has its status bit set, reads "not busy", and only later, in a polling loop, the
// handler runs, starts and drains the whole queue; the kick then starts the empty slot after it, which nothing ever finishes,
// and the game waits forever (black screen after the opening films). So the handlers run here, nested like those a system
// call runs: the caller's registers are saved and restored around them. A thread switch they ask for waits for the next
// preemption point, as before.
void take_pending(Cpu &c) {
    if (g_in_handler || !interrupts_enabled()) return;
    for (unsigned guard = 0; guard < 16; ++guard) {
        const std::uint32_t pending = hw::intc_pending();
        const std::uint32_t dmac = hw::dmac_pending();
        if (!pending && !dmac) break;
        if (dmac) run_dmac(c, static_cast<unsigned>(std::countr_zero(dmac)));
        else run_intc(c, static_cast<unsigned>(std::countr_zero(pending)));
    }
}

void on_vblank_start() {
    ++g_pace_count.refreshes;
    static const bool trace_film = std::getenv("PS2_TRACE_DISPLAY") != nullptr;
    if (g_pace.every > 1 || trace_film) [[unlikely]] {  // a film is playing while the video decoder is given work: no hold (pace.hpp, kFilmRefreshes)
        const std::uint64_t decoded = ipu::decode_commands();
        if (decoded != g_pace_decoded) {
            if (g_pace.every > 1) g_pace.decoder(frame_count());
            if (trace_film) std::fprintf(stderr, "[ipu] f%llu %llu decode commands\n", static_cast<unsigned long long>(frame_count()),
                                         static_cast<unsigned long long>(decoded - g_pace_decoded));
        }
        g_pace_decoded = decoded;
    }
    if (g_pace_held) [[unlikely]] pace_release();
    if (!g_vsync_flag) return;
    st32(g_vsync_flag, 1);
    if (g_vsync_data) st64(g_vsync_data, hw::gs_csr());
    g_vsync_flag = g_vsync_data = 0;
}

void wake_idle() { g_reschedule = true; }

void pace_setup(int every, const char *source) {
    g_pace.every = every > 1 ? every : 1;
    if (g_pace.every > 1) std::fprintf(stderr, "[pace] holding the game to one picture every %d refreshes (%s)\n", g_pace.every, source);
    else if (source && *source) std::fprintf(stderr, "[pace] off (%s)\n", source);
}

int pace_every() { return g_pace.every; }

void pace_picture() {
    const std::uint64_t frame = frame_count();
    g_pace_count.picture(frame);
    if (g_pace.every <= 1) return;
    const std::uint64_t until = g_pace.picture(frame);
    if (!until) return;
    g_pace_until = until;
    g_pace_thread = g_in_handler ? -1 : g_current;
    g_reschedule = true;  // served at the next safe point (service), at most one time slice later
}

void pace_report() {
    const pace::Count &n = g_pace_count;
    if (!n.refreshes) return;
    char pace[64];
    if (g_pace.every > 1) std::snprintf(pace, sizeof pace, "pace: one picture every %d refreshes", g_pace.every);
    else std::snprintf(pace, sizeof pace, "pace: off");
    if (!n.pictures) {
        std::fprintf(stderr, "[pace] the shown buffer (DISPFB) never changed in %llu refreshes: the game copies its pictures into one buffer "
                             "(or showed none), so this count cannot tell how often it shows a new one (%s)\n",
                     static_cast<unsigned long long>(n.refreshes), pace);
        return;
    }
    std::fprintf(stderr, "[pace] %llu new pictures in %llu refreshes (one every %.2f); gaps of 1 refresh %llu, 2 %llu, 3 %llu, 4 or more %llu; "
                         "held %llu times (%s)\n",
                 static_cast<unsigned long long>(n.pictures), static_cast<unsigned long long>(n.refreshes),
                 static_cast<double>(n.refreshes) / static_cast<double>(n.pictures), static_cast<unsigned long long>(n.gaps[0]),
                 static_cast<unsigned long long>(n.gaps[1]), static_cast<unsigned long long>(n.gaps[2]), static_cast<unsigned long long>(n.gaps[3]),
                 static_cast<unsigned long long>(n.holds), pace);
}

void dump() {
    for (const auto &[id, t] : g_threads) {
        std::fprintf(stderr, "[thread] %d status %d prio %d wait %d/%d pc 0x%08X ra 0x%08X\n", id, t.status, t.priority, t.wait, t.wait_id,
                     id == g_current ? g_cpu.pc : t.context.pc, id == g_current ? g_cpu.r[31].w[0] : t.context.r[31].w[0]);
        const std::uint32_t sp = id == g_current ? g_cpu.r[29].w[0] : t.context.r[29].w[0];
        std::fprintf(stderr, "[thread]   stack:");
        for (std::uint32_t i = 0; i < 512 && sp + i * 4 < kRamSize; ++i) {
            const std::uint32_t v = load<std::uint32_t>(g_ram + sp + i * 4);
            if (v >= 0x00100000u && v < 0x00617A14u && has_code(v) && (v & 3u) == 0) std::fprintf(stderr, " %08X", v);
        }
        std::fprintf(stderr, "\n");
    }
    for (const auto &[id, s] : g_semas)
        if (!s.waiters.empty()) std::fprintf(stderr, "[sema] %d count %d waiters %zu\n", id, s.count, s.waiters.size());
}

void handle_syscall(Cpu &c, std::uint32_t pc) {
    const cost::EeScope syscall_time(cost::kEeSyscall);
    std::uint32_t n = c.r[3].w[0];
    const bool interrupt_variant = (n & 0x80000000u) != 0;
    if (interrupt_variant) n = 0u - n;
    crash::note_syscall(n, pc);  // a crash report names the game's last system call (one relaxed store)
    if (n < 0x100u) {
        const std::uint32_t custom = ld32(kSyscallTable + n * 4u);
        if (custom && has_code(custom & 0x1FFFFFFFu)) {
            const std::uint32_t result = run_guest(c, custom & 0x1FFFFFFFu, arg(c, 0), arg(c, 1), arg(c, 2), c.r[28].w[0], arg(c, 3));
            ret(c, static_cast<std::int32_t>(result));
            return;
        }
    }
    // PS2_TRACE_SYS=2B,3C shows only these syscalls in the trace (a hex list), for games that call a few of them millions of times.
    static const char *trace_only = std::getenv("PS2_TRACE_SYS");
    const auto trace_shown = [&] {
        if (!trace_only) return true;
        for (const char *p = trace_only; *p;) {
            char *end = nullptr;
            const unsigned long v = std::strtoul(p, &end, 16);
            if (end == p) { ++p; continue; }
            if (v == n) return true;
            p = end;
        }
        return false;
    };
    if (g_options.trace_syscalls && trace_shown())
        std::fprintf(stderr, "[sys] f%llu %s(0x%02X) %08X %08X %08X %08X from 0x%08X ra 0x%08X thread %d\n",
                     static_cast<unsigned long long>(frame_count()), syscall_name(n), n, arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3), pc, c.r[31].w[0], g_current);
    switch (n) {
    case 0x02: hw::gs_set_crt(arg(c, 0), arg(c, 1), arg(c, 2)); ret(c, 0); break;
    case 0x04: halt("Exit"); break;
    case 0x06: case 0x07: halt("program asked to run another executable"); break;
    case 0x10: add_handler(c, g_intc_handlers); break;
    case 0x11: remove_handler(c, g_intc_handlers); break;
    case 0x12: add_handler(c, g_dmac_handlers); break;
    case 0x13: remove_handler(c, g_dmac_handlers); break;
    case 0x14: case 0x1A: ret(c, hw::intc_set_mask(arg(c, 0), true) ? 1 : 0); break;
    case 0x15: case 0x1B: ret(c, hw::intc_set_mask(arg(c, 0), false) ? 1 : 0); break;
    case 0x16: case 0x1C: ret(c, hw::dmac_set_mask(arg(c, 0), true) ? 1 : 0); break;
    case 0x17: case 0x1D: ret(c, hw::dmac_set_mask(arg(c, 0), false) ? 1 : 0); break;
    case 0x18: case 0x1E: case 0xFC: case 0xFE: {
        const int id = lowest_free(g_alarms, 64);
        if (id < 0) { ret(c, -1); break; }
        g_alarms[id] = Alarm{arg(c, 1), arg(c, 2), c.r[28].w[0], now() + static_cast<std::uint64_t>(arg(c, 0) & 0xFFFFu) * hblank_cycles()};
        arm_alarm(id);
        ret(c, id);
        break;
    }
    case 0x19: case 0x1F: case 0xFD: case 0xFF: g_alarms.erase(static_cast<int>(arg(c, 0))); ret(c, 0); break;
    case 0x20: ret(c, create_thread(c)); break;
    case 0x21: {
        // Only a dormant thread can be deleted, so never the running one.
        Thread *t = thread(static_cast<int>(arg(c, 0)));
        if (!t || t->status != kDormant) { ret(c, -1); break; }
        ret(c, t->id);
        g_threads.erase(t->id);
        break;
    }
    case 0x22: {
        Thread *t = thread(static_cast<int>(arg(c, 0)));
        if (!t) { ret(c, -1); break; }
        reset_thread(*t, arg(c, 1));
        ret(c, t->id);
        make_ready(*t);
        reschedule(c);
        break;
    }
    case 0x23: exit_current(c, false); break;
    case 0x24: exit_current(c, true); break;
    case 0x25: case 0x26: {
        // The running thread and a dormant one cannot be terminated.
        Thread *t = thread(static_cast<int>(arg(c, 0)));
        if (!t || t == current() || t->status == kDormant) { ret(c, -1); break; }
        for (auto &[id, s] : g_semas) s.waiters.erase(std::remove(s.waiters.begin(), s.waiters.end(), t->id), s.waiters.end());
        make_dormant(*t);
        ret(c, t->id);
        break;
    }
    case 0x29: case 0x2A: {
        Thread *t = thread(static_cast<int>(arg(c, 0)));
        if (!t) { ret(c, -1); break; }
        ret(c, t->priority);
        t->priority = static_cast<int>(arg(c, 1)) & (kMaxPriority - 1);
        if (t->status == kReady) t->order = ++g_order;
        if (n == 0x29) reschedule(c);
        else g_reschedule = true;
        break;
    }
    case 0x2B: case 0x2C: {
        const int prio = static_cast<int>(arg(c, 0)) & (kMaxPriority - 1);
        Thread *t = current();
        ret(c, prio);
        if (t && t->priority == prio) {
            t->order = ++g_order;
        } else {
            Thread *first = nullptr;
            for (auto &[id, x] : g_threads)
                if (x.status == kReady && x.priority == prio && (!first || x.order < first->order)) first = &x;
            if (first) first->order = ++g_order;
        }
        if (n == 0x2B) reschedule(c);
        else g_reschedule = true;
        break;
    }
    case 0x2D: case 0x2E: {
        Thread *t = thread(static_cast<int>(arg(c, 0)));
        if (t && (t->status == kWait || t->status == kWaitSuspend) && t->wait != kWaitPace) {
            for (auto &[id, s] : g_semas) s.waiters.erase(std::remove(s.waiters.begin(), s.waiters.end(), t->id), s.waiters.end());
            release(*t, -418);
            if (n == 0x2D) reschedule(c);
        }
        ret(c, t ? t->id : -1);
        break;
    }
    case 0x2F: ret(c, g_current); break;
    case 0x30: case 0x31: {
        const int id = static_cast<int>(arg(c, 0));
        write_thread_status(id, arg(c, 1));
        // The kernel returns the status of the thread slot, which is 0 once its thread is gone; a game that waits for a worker
        // thread to disappear polls for that (follows upstream 507fe38). Ids outside the 256 slots still give -1.
        const Thread *t = thread(id);
        const int status = t && t->wait == kWaitPace ? (t->status == kWaitSuspend ? kSuspend : kReady) : t ? t->status : 0;
        ret(c, t ? status : id >= 0 && id < 256 ? 0 : -1);
        break;
    }
    case 0x32: {
        Thread *t = current();
        ret(c, g_current);
        if (t->wakeups > 0) { --t->wakeups; break; }
        block_current(c, kWaitSleep, 0);
        break;
    }
    case 0x33: case 0x34: {
        // A thread cannot wake itself, and a dormant thread has nothing to wake. The interrupt variant
        // keeps counting for the thread it interrupted.
        Thread *t = thread(static_cast<int>(arg(c, 0)));
        if (!t || t->status == kDormant || (n == 0x33 && t == current())) { ret(c, -1); break; }
        ret(c, t->id);
        if (t->wait == kWaitSleep) {
            release(*t, t->id);
            if (n == 0x33) reschedule(c);
        } else {
            ++t->wakeups;
        }
        break;
    }
    case 0x35: case 0x36: {
        Thread *t = thread(static_cast<int>(arg(c, 0)));
        ret(c, t ? t->wakeups : -1);
        if (t) t->wakeups = 0;
        break;
    }
    case 0x37: case 0x38: {
        // A thread is suspended once: a dormant or already suspended thread fails.
        Thread *t = thread(static_cast<int>(arg(c, 0)));
        if (!t || t->status == kDormant || t->status == kSuspend || t->status == kWaitSuspend) { ret(c, -1); break; }
        ret(c, t->id);
        if (t->status == kWait) t->status = kWaitSuspend;
        else if (t->status == kReady) t->status = kSuspend;
        else if (n == 0x37) {
            // The running thread shows as suspended at once, but only stops if another thread is ready to run.
            t->status = kSuspend;
            if (best_ready()) reschedule(c);
        }
        break;
    }
    case 0x39: case 0x3A: {
        // Only a suspended thread can be resumed, so not the running one.
        Thread *t = thread(static_cast<int>(arg(c, 0)));
        if (!t || (t->status != kSuspend && t->status != kWaitSuspend)) { ret(c, -1); break; }
        ret(c, t->id);
        if (t->status == kWaitSuspend) t->status = kWait;
        else if (t == current()) t->status = kRun;
        else make_ready(*t);
        if (n == 0x39) reschedule(c);
        break;
    }
    case 0x3C: {
        Thread *t = current();
        const std::uint32_t stack = arg(c, 1), size = arg(c, 2);
        const std::uint32_t top = stack == 0xFFFFFFFFu ? kRamSize - 0x1000u : stack + size;
        t->stack = top - size;
        t->stack_size = size;
        t->gp = arg(c, 0);
        if (const std::uint32_t args = arg(c, 3); args && g_boot_argv) {
            const std::uint32_t count = std::min<std::uint32_t>(g_boot_argc, 16u);
            std::uint32_t payload = args + 4u + 16u * 4u;
            const std::uint32_t end = payload + 256u;
            std::uint32_t used = 0;
            for (std::uint32_t i = 0; i < count; ++i) {
                const std::uint32_t from = ld32(g_boot_argv + 4u * i);
                st32(args + 4u + 4u * i, payload);
                std::uint32_t k = 0;
                for (; payload + k + 1u < end; ++k) {
                    const std::uint8_t ch = ld8(from + k);
                    st8(payload + k, ch);
                    if (!ch) break;
                }
                st8(payload + k, 0);
                payload += k + 1u;
                ++used;
                if (payload >= end) break;
            }
            st32(args, used);
        }
        ret(c, top - kContextReserve);
        break;
    }
    case 0x3D: {
        Thread *t = current();
        t->heap = arg(c, 1) == 0xFFFFFFFFu ? t->stack : arg(c, 0) + arg(c, 1);
        ret(c, t->heap);
        break;
    }
    case 0x3E: ret(c, current()->heap); break;
    case 0x40: {
        const std::uint32_t p = arg(c, 0);
        Semaphore s;
        s.count = static_cast<int>(ld32(p + 0));
        s.max = static_cast<int>(ld32(p + 4));
        s.init = static_cast<int>(ld32(p + 8));
        s.attr = ld32(p + 16);
        s.option = ld32(p + 20);
        s.count = s.init;
        const int id = lowest_free(g_semas, 256, 0);
        if (id < 0) { ret(c, -1); break; }
        g_semas[id] = s;
        index_semas();
        ret(c, id);
        break;
    }
    case 0x41: {
        auto it = g_semas.find(static_cast<int>(arg(c, 0)));
        if (it == g_semas.end()) { ret(c, -1); break; }
        for (int waiter : it->second.waiters)
            if (Thread *t = thread(waiter)) release(*t, -425);
        g_semas.erase(it);
        index_semas();
        ret(c, static_cast<std::int32_t>(arg(c, 0)));
        reschedule(c);
        break;
    }
    case 0x42: signal_sema(c, static_cast<int>(arg(c, 0)), false); break;
    case 0x43: signal_sema(c, static_cast<int>(arg(c, 0)), true); break;
    case 0x44: wait_sema(c, static_cast<int>(arg(c, 0))); break;
    case 0x45: case 0x46: {
        auto it = g_semas.find(static_cast<int>(arg(c, 0)));
        if (it == g_semas.end() || it->second.count <= 0) { ret(c, -1); break; }
        --it->second.count;
        ret(c, it->first);
        break;
    }
    case 0x47: case 0x48: {
        auto it = g_semas.find(static_cast<int>(arg(c, 0)));
        if (it == g_semas.end()) { ret(c, -1); break; }
        const std::uint32_t p = arg(c, 1);
        st32(p + 0, static_cast<std::uint32_t>(it->second.count));
        st32(p + 4, static_cast<std::uint32_t>(it->second.max));
        st32(p + 8, static_cast<std::uint32_t>(it->second.init));
        st32(p + 12, static_cast<std::uint32_t>(it->second.waiters.size()));
        st32(p + 16, it->second.attr);
        st32(p + 20, it->second.option);
        ret(c, it->first);
        break;
    }
    case 0x4A: g_osd_config = ld32(arg(c, 0)); ret(c, 0); break;
    case 0x4B: st32(arg(c, 0), g_osd_config); ret(c, 0); break;
    case 0x64: case 0x68:
        // FlushCache(2) invalidates instructions; (3) invalidates both caches.
        // A rewritten window must be matched again before its native code runs.
        if (arg(c, 0) == 2 || arg(c, 0) == 3) invalidate_window_instances();
        ret(c, 0);
        break;
    // KSeg0 (0x60), EnableCache (0x61), DisableCache (0x62): cache and segment controls. The numbers are those of
    // ps2sdk's syscallnr.h (AFL-2.0); EnableCache/DisableCache take CPU_DATA_CACHE (1) and CPU_INSTRUCTION_CACHE (2) in
    // their argument (ps2sdk kernel.h). The recompiled code has no caches to switch, so they do nothing and return 0.
    case 0x60: case 0x61: case 0x62: ret(c, 0); break;
    // SetTLBEntry: ps2sdk's exit code writes all 48 entries back. The memory map is fixed here, so the entry is accepted and dropped.
    case 0x56: ret(c, 0); break;
    case 0x5B: case 0x6B: ret(c, 0); break;
    case 0x70: ret(c, static_cast<std::int64_t>(hw::gs_imr())); break;
    case 0x71: { const std::uint64_t old = hw::gs_imr(); hw::gs_set_imr(arg(c, 0)); ret(c, static_cast<std::int64_t>(old)); break; }
    case 0x73: g_vsync_flag = arg(c, 0); g_vsync_data = arg(c, 1); ret(c, 0); break;
    case 0x74:
        if (arg(c, 0) < 0x100u) st32(kSyscallTable + arg(c, 0) * 4u, arg(c, 1));
        else std::fprintf(stderr, "[sys] SetSyscall(0x%X) not supported\n", arg(c, 0));
        ret(c, 0);
        break;
    case 0x76: ret(c, sif::dma_stat(arg(c, 0))); break;
    case 0x77: {
        if (g_options.trace_io) {
            const std::uint32_t list = arg(c, 0), count = arg(c, 1);
            std::fprintf(stderr, "[sys] SifSetDma from pc 0x%08X: %u transfers\n", pc, count);
            for (std::uint32_t i = 0; i < count && i < 4; ++i)
                std::fprintf(stderr, "[sys]   %08X -> %08X size %u\n", ld32(list + i * 16), ld32(list + i * 16 + 4), ld32(list + i * 16 + 8));
        }
        ret(c, sif::set_dma(arg(c, 0), arg(c, 1)));
        request_iop_sync();
        break;
    }
    case 0x78:
        if (interrupt_variant) sif::packet_processed();
        ret(c, 0);
        break;
    case 0x79: sif::set_reg(arg(c, 0), arg(c, 1)); ret(c, 0); break;
    case 0x7A: ret(c, static_cast<std::int32_t>(sif::get_reg(arg(c, 0)))); break;
    case 0x7C: {
        // Deci2Call: a retail console has no DECI2 manager, so opening a socket fails. A game
        // that gets a valid socket sends its TTY output over it and waits forever for the
        // write-done event that only a debugger would deliver.
        const std::uint32_t fn = arg(c, 0);
        ret(c, fn >= 1 && fn <= 6 ? -1 : 0);
        break;
    }
    case 0x7E: ret(c, 0); break;
    case 0x7F: ret(c, kRamSize); break;
    default:
        std::fprintf(stderr, "[sys] unhandled syscall 0x%02X from 0x%08X\n", n, pc);
        ret(c, 0);
        break;
    }
}

namespace {

const char *syscall_name(std::uint32_t n) {
    switch (n) {
    case 0x02: return "GsSetCrt";
    case 0x04: return "Exit";
    case 0x06: return "LoadExecPS2";
    case 0x07: return "ExecPS2";
    case 0x10: return "AddIntcHandler";
    case 0x11: return "RemoveIntcHandler";
    case 0x12: return "AddDmacHandler";
    case 0x13: return "RemoveDmacHandler";
    case 0x14: return "EnableIntc";
    case 0x15: return "DisableIntc";
    case 0x16: return "EnableDmac";
    case 0x17: return "DisableDmac";
    case 0x18: return "SetAlarm";
    case 0x19: return "ReleaseAlarm";
    case 0x1A: return "iEnableIntc";
    case 0x1B: return "iDisableIntc";
    case 0x1C: return "iEnableDmac";
    case 0x1D: return "iDisableDmac";
    case 0x1E: return "iSetAlarm";
    case 0x1F: return "iReleaseAlarm";
    case 0x20: return "CreateThread";
    case 0x21: return "DeleteThread";
    case 0x22: return "StartThread";
    case 0x23: return "ExitThread";
    case 0x24: return "ExitDeleteThread";
    case 0x25: return "TerminateThread";
    case 0x26: return "iTerminateThread";
    case 0x29: return "ChangeThreadPriority";
    case 0x2A: return "iChangeThreadPriority";
    case 0x2B: return "RotateThreadReadyQueue";
    case 0x2C: return "iRotateThreadReadyQueue";
    case 0x2D: return "ReleaseWaitThread";
    case 0x2E: return "iReleaseWaitThread";
    case 0x2F: return "GetThreadId";
    case 0x30: return "ReferThreadStatus";
    case 0x31: return "iReferThreadStatus";
    case 0x32: return "SleepThread";
    case 0x33: return "WakeupThread";
    case 0x34: return "iWakeupThread";
    case 0x35: return "CancelWakeupThread";
    case 0x36: return "iCancelWakeupThread";
    case 0x37: return "SuspendThread";
    case 0x38: return "iSuspendThread";
    case 0x39: return "ResumeThread";
    case 0x3A: return "iResumeThread";
    case 0x3C: return "SetupThread";
    case 0x3D: return "SetupHeap";
    case 0x3E: return "EndOfHeap";
    case 0x40: return "CreateSema";
    case 0x41: return "DeleteSema";
    case 0x42: return "SignalSema";
    case 0x43: return "iSignalSema";
    case 0x44: return "WaitSema";
    case 0x45: return "PollSema";
    case 0x46: return "iPollSema";
    case 0x47: return "ReferSemaStatus";
    case 0x48: return "iReferSemaStatus";
    case 0x4A: return "SetOsdConfigParam";
    case 0x4B: return "GetOsdConfigParam";
    case 0x56: return "SetTLBEntry";
    case 0x5B: return "GetEntryAddress";
    case 0x60: return "KSeg0";
    case 0x61: return "EnableCache";
    case 0x62: return "DisableCache";
    case 0x64: return "FlushCache";
    case 0x6B: return "SifStopDma";
    case 0x68: return "iFlushCache";
    case 0x70: return "GsGetIMR";
    case 0x71: return "GsPutIMR";
    case 0x73: return "SetVSyncFlag";
    case 0x74: return "SetSyscall";
    case 0x76: return "SifDmaStat";
    case 0x77: return "SifSetDma";
    case 0x78: return "SifSetDChain";
    case 0x79: return "SifSetReg";
    case 0x7A: return "SifGetReg";
    case 0x7C: return "Deci2Call";
    case 0x7E: return "MachineType";
    case 0x7F: return "GetMemorySize";
    default: return "?";
    }
}

}

}

namespace ps2 {

void syscall(Cpu &c, std::uint32_t pc) {
    if (kernel::g_text_call) {
        // Large original malloc requests call newlib _sbrk(3437e0), whose
        // source-pinned EndOfHeap stub only reads this thread's heap limit.
        // Do NOT run the general syscall scheduler/alarms while in this call.
        auto *thread=kernel::current();
        if(pc==0x3430c4 && c.pc==0x3430c8 && c.r[3].w[0]==0x3e &&
           c.r[31].w[0]==0x343838 && c.r[28].w[0]==0xa7ea70 &&
           kernel::g_in_handler && kernel::g_guest_calls.size()==1 &&
           kernel::g_guest_calls.back()==0x100388 && thread &&
           thread->heap>=0xd27c70 && thread->heap<=kRamSize &&
           ld32(0x3430c0)==0x2403003e && ld32(0x3430c4)==0x0000000c &&
           ld32(0x3430c8)==0x03e00008 && ld32(0x3430cc)==0 &&
           ld32(0x343830)==0x0c0d0c30 && ld32(0x343834)==0x00448021){
            kernel::ret(c,thread->heap);return;
        }
        std::fprintf(stderr,"[at1-heap-syscall] pc=%08x number=%08x a0=%08x a1=%08x ra=%08x\n",pc,c.r[3].w[0],c.r[4].w[0],c.r[5].w[0],c.r[31].w[0]);
        halt("unexpected syscall during checked AT1 allocator"); throw std::runtime_error("AT1 heap syscall/partial state; cold boot required");
    }
    ++hw::g_slow_seq;  // a system call is something a waiting loop is not skipped over (hw.cpp, spin_watch)
    kernel::handle_syscall(c, pc);
    // On the console a system call returns with ERET, and an interrupt that is pending and enabled at that moment is taken at
    // once, before the next instruction of the caller. That matters when the call itself unmasked it: EnableDmac(1) with the
    // channel's status bit already set (a transfer that ended while the channel was masked) runs the DMAC handler right on
    // return. Without this the handler ran only at the next preemption point, some instructions later, after the caller had
    // already looked at the state the handler changes (GTA Vice City's DMA queue: the kick saw "not busy", the handler then
    // started and drained the queue, and the kick started an empty slot that nothing ever finished: black screen after the films).
    if (kernel::interruptible() && (hw::intc_pending() || hw::dmac_pending())) c.pc |= kUnwind;
}

std::uint32_t mfc0(Cpu &c, std::uint32_t reg, std::uint32_t) {
    switch (reg) {
    case 9: return static_cast<std::uint32_t>(now());
    case 12: return c.cop0[12];
    case 15: return 0x2E20u;
    default: return c.cop0[reg];
    }
}

void mtc0(Cpu &c, std::uint32_t reg, std::uint32_t value) {
    const bool was = kernel::interrupts_enabled();
    c.cop0[reg] = value;
    if (reg == 12 && !was) kernel::take_pending(c);
}

std::uint32_t eret(Cpu &c) {
    std::uint32_t &status = c.cop0[12];
    if (status & 4u) {
        status &= ~4u;
        return c.cop0[30];
    }
    status &= ~2u;
    return c.cop0[14];
}

void set_interrupts(Cpu &c, bool enabled) {
    const bool was = kernel::interrupts_enabled();
    c.cop0[12] = enabled ? (c.cop0[12] | 0x10000u) : (c.cop0[12] & ~0x10000u);
    if (enabled && !was) kernel::take_pending(c);
}

}

namespace ps2::kernel {

std::function<void()> alarm_action(int id) {
    return [id]() { fire_alarm(id); };
}

void state(ps2::state::Stream &s) {
    s.tag("eekern");
    if (s.saving() && (g_in_handler || !g_guest_calls.empty())) throw std::runtime_error("the EE is inside an interrupt handler");
    if (s.loading()) renew_machine_incarnation();
    s.map(g_threads);
    s.map(g_semas, [&s](Semaphore &v) {
        s.pod(v.count);
        s.pod(v.max);
        s.pod(v.init);
        s.pod(v.attr);
        s.pod(v.option);
        s.deque(v.waiters);
    });
    index_semas();
    s.vec(g_intc_handlers);
    s.vec(g_dmac_handlers);
    s.map(g_alarms);
    s.pod(g_current);
    s.pod(g_next_handler);
    s.pod(g_order);
    s.pod(g_reschedule);
    s.vec(g_pending_alarms);
    s.pod(g_vsync_flag);
    s.pod(g_vsync_data);
    s.pod(g_osd_config);
    s.pod(g_boot_argc);
    s.pod(g_boot_argv);
    if (s.version() >= 10) {  // the picture pace's last picture and a hold that is due (an older state has neither)
        s.pod(g_pace.have_last);
        s.pod(g_pace.last);
        s.pod(g_pace_until);
        s.pod(g_pace_thread);
    } else if (s.loading()) {
        g_pace.have_last = false;
        g_pace_until = 0;
        g_pace_thread = 0;
    }
    if (s.loading()) {
        // Decoder activity is transient host state, not part of the save format.
        // Never carry a future film deadline across a load to an older frame.
        g_pace.film_until = 0;
        g_pace_decoded = ipu::decode_commands();
        g_pace_held = 0;
        for (const auto &[id, t] : g_threads) {
            g_pace_held += t.wait == kWaitPace;
            if (t.status!=kDormant) renew_thread_incarnation(id);
        }
    }
}

}









