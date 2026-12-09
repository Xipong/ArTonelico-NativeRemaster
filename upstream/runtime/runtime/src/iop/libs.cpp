#include "kernel.hpp"

#include "hw.hpp"
#include "native_memory.hpp"

#include "ps2/state.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <vector>

// Guest pointers and sizes that reach past the end of a memory. Real games never pass such values; a bad call or a damaged module
// may. These helpers are shared by the IOP's files (sif.cpp, io.cpp, cdvd.cpp, cdvdfsv.cpp, spu2.cpp declare them where they use them).
namespace ps2::iop {

// The first few are said with what was done about them, so a game that does it in a loop does not flood the log.
void bad_span(const char *what, std::uint32_t address, std::uint64_t size, const char *outcome) {
    static std::atomic<unsigned> said{0};
    const unsigned n = said.fetch_add(1, std::memory_order_relaxed);
    if (n < 8)
        std::fprintf(stderr, "[iop] %s: 0x%08X size 0x%llX reaches past the end of memory, %s%s\n", what, address,
                     static_cast<unsigned long long>(size), outcome, n == 7 ? " (further ones are not shown)" : "");
}

namespace {
bool ram_fits(std::uint32_t a, std::uint64_t n) { return (phys(a) & (kRamSize - 1)) + n <= kRamSize; }
}

// Writes n bytes into IOP memory at the masked address: one memcpy as before when they fit, else byte by byte round the 2 MiB
// (the RAM is mirrored), so a string or a block near the end never lands past g_ram.
void put_ram(const char *what, std::uint32_t dst, const void *data, std::size_t n) {
    if (ram_fits(dst, n)) { std::memcpy(ram_ptr(dst), data, n); return; }
    bad_span(what, dst, n, "written round to the start");
    const auto *bytes = static_cast<const std::uint8_t *>(data);
    for (std::size_t i = 0; i < n; ++i) *ram_ptr(dst + static_cast<std::uint32_t>(i)) = bytes[i];
}

// The same for a fill. More than the whole memory is cut to 2 MiB (after one round every byte has the value anyway).
void fill_ram(const char *what, std::uint32_t dst, std::uint8_t value, std::uint64_t n) {
    if (ram_fits(dst, n)) { std::memset(ram_ptr(dst), value, static_cast<std::size_t>(n)); return; }
    bad_span(what, dst, n, "written round to the start");
    n = std::min<std::uint64_t>(n, kRamSize);
    for (std::uint32_t i = 0; i < n; ++i) *ram_ptr(dst + i) = value;
}

}

namespace ps2::iop::kernel {

namespace {

constexpr int kErrorUnknownThread = -407;
constexpr int kErrorUnknownSema = -408;
constexpr int kErrorUnknownEvent = -409;

void copy_ram_string(const char *what, std::uint32_t dst, std::uint32_t src) {
    const auto length = native_memory::find({g_ram, kRamSize}, phys(src) & (kRamSize - 1), 4096, 0);
    if (ram_fits(src, length) && ram_fits(dst, length + 1)) {
        // The old temporary captured the source before any destination store.
        // One memmove preserves that snapshot even for overlapping RAM aliases;
        // the terminator is written afterwards, including at the 4096-byte cap.
        std::memmove(ram_ptr(dst), ram_ptr(src), length);
        ram_ptr(dst)[length] = 0;
        return;
    }
    // Wrapped source/destination ranges need a snapshot across both pieces.
    const std::string snapshot = ram_string(src, 4096);
    put_ram(what, dst, snapshot.c_str(), snapshot.size() + 1);
}

std::string format(Cpu &c, std::uint32_t fmt_address, int first) {
    const std::string fmt = ram_string(fmt_address, 1024);
    std::string out;
    int next = first;
    for (std::size_t i = 0; i < fmt.size(); ++i) {
        if (fmt[i] != '%') { out += fmt[i]; continue; }
        std::string spec = "%";
        ++i;
        while (i < fmt.size() && std::strchr("-+ #0", fmt[i])) spec += fmt[i++];
        while (i < fmt.size() && (std::isdigit(static_cast<unsigned char>(fmt[i])) || fmt[i] == '.')) spec += fmt[i++];
        while (i < fmt.size() && (fmt[i] == 'l' || fmt[i] == 'h')) ++i;
        if (i >= fmt.size()) break;
        const char conv = fmt[i];
        char buf[512];
        switch (conv) {
        case 'd': case 'i': std::snprintf(buf, sizeof buf, (spec + "d").c_str(), static_cast<int>(arg(c, next++))); break;
        case 'u': std::snprintf(buf, sizeof buf, (spec + "u").c_str(), arg(c, next++)); break;
        case 'x': case 'X': case 'o': std::snprintf(buf, sizeof buf, (spec + conv).c_str(), arg(c, next++)); break;
        case 'p': std::snprintf(buf, sizeof buf, "%08x", arg(c, next++)); break;
        case 'c': std::snprintf(buf, sizeof buf, (spec + "c").c_str(), static_cast<int>(arg(c, next++))); break;
        case 's': std::snprintf(buf, sizeof buf, (spec + "s").c_str(), ram_string(arg(c, next++)).c_str()); break;
        case '%': std::snprintf(buf, sizeof buf, "%%"); break;
        default: std::snprintf(buf, sizeof buf, "%s%c", spec.c_str(), conv); break;
        }
        out += buf;
    }
    return out;
}

// PS2_TTY_FRAME=1 writes the frame number in front of every line the IOP modules print, to find out when in the game they speak.
void print(const std::string &text) {
    static std::string line;
    static const bool with_frame = std::getenv("PS2_TTY_FRAME") != nullptr;
    for (char ch : text) {
        if (ch == '\n') {
            if (with_frame) std::fprintf(stderr, "[iop-tty f%llu] %s\n", static_cast<unsigned long long>(ps2::frames_run()), line.c_str());
            else std::fprintf(stderr, "[iop-tty] %s\n", line.c_str());
            line.clear();
        } else if (ch != '\r') {
            line += ch;
        }
    }
}

struct Sema {
    int count, max;
    std::uint32_t attr, option;
    std::deque<int> waiters;
};

struct EventFlag {
    std::uint32_t bits, attr, option;
    std::deque<int> waiters;
};

struct Alarm {
    std::uint32_t handler, arg;
    bool active;
};

std::map<int, Sema> g_semas;
std::map<int, EventFlag> g_events;
std::vector<int> g_vblank_start_waiters, g_vblank_end_waiters;
std::map<std::uint64_t, Alarm> g_alarms;
std::uint64_t g_next_alarm = 1;
int g_next_object = 1;
std::uint32_t g_next_hard_timer = 1;

void signal_sema(Cpu &c, int id, bool from_interrupt) {
    auto it = g_semas.find(id);
    if (it == g_semas.end()) { c.r[2] = static_cast<std::uint32_t>(kErrorUnknownSema); return; }
    Sema &s = it->second;
    c.r[2] = 0;
    if (!s.waiters.empty()) {
        const int t = s.waiters.front();
        s.waiters.pop_front();
        if (Thread *th = thread(t)) wake(*th, 0);
        if (!from_interrupt) reschedule();
    } else if (s.count < s.max || s.max <= 0) {
        ++s.count;
    }
}

bool event_matches(const EventFlag &e, std::uint32_t bits, std::uint32_t mode) {
    return (mode & 1u) ? (e.bits & bits) != 0 : (e.bits & bits) == bits;
}

void event_take(EventFlag &e, std::uint32_t bits, std::uint32_t mode, std::uint32_t result_ptr) {
    if (result_ptr) write32(result_ptr, e.bits);
    if (mode & 0x10u) e.bits &= ~bits;
    if (mode & 0x20u) e.bits = 0;
}

void set_event(Cpu &c, int id, std::uint32_t bits, bool from_interrupt) {
    auto it = g_events.find(id);
    if (it == g_events.end()) { c.r[2] = static_cast<std::uint32_t>(kErrorUnknownEvent); return; }
    EventFlag &e = it->second;
    e.bits |= bits;
    c.r[2] = 0;
    for (auto w = e.waiters.begin(); w != e.waiters.end();) {
        Thread *t = thread(*w);
        if (t && event_matches(e, t->event_bits, t->event_mode)) {
            event_take(e, t->event_bits, t->event_mode, t->event_result);
            wake(*t, 0);
            w = e.waiters.erase(w);
            if (!from_interrupt) reschedule();
        } else {
            ++w;
        }
    }
}

struct HardTimer {
    std::uint32_t compare = 0, handler = 0, common = 0, source = 1, prescale = 1;
    bool running = false;
    std::uint64_t generation = 0;
};
std::map<std::uint32_t, HardTimer> g_hard_timers;

std::uint64_t timer_cycles(const HardTimer &t, std::uint32_t ticks) {
    const std::uint64_t per_tick = (t.source & 4u) ? 2343u : std::max<std::uint32_t>(t.prescale, 1u);
    return std::max<std::uint64_t>(static_cast<std::uint64_t>(ticks) * per_tick, 1u);
}

void arm_hard_timer(std::uint32_t id);

// Allocation metadata is part of version 61 checkpoints. Retail timers run
// through SetupHardTimer/SetTimerHandler and the callback scheduler below.
struct TimerAllocation {
    std::uint32_t compare = 0, mode = 0, source = 1, prescale = 1, line = 14;
    std::uint64_t generation = 0;
};
std::map<std::uint32_t, TimerAllocation> g_timer_allocations;
std::uint32_t g_irq_timers_16 = 0, g_irq_timers_32 = 0;

void fire_hard_timer(std::uint32_t id, std::uint64_t generation) {
    auto it = g_hard_timers.find(id);
    if (it == g_hard_timers.end() || !it->second.running || it->second.generation != generation || !it->second.handler) return;
    const std::uint32_t next = call_guest(it->second.handler, it->second.common);
    it = g_hard_timers.find(id);
    if (it == g_hard_timers.end() || !it->second.running || it->second.generation != generation) return;
    if (!next) {
        it->second.running = false;
        return;
    }
    it->second.compare = next;
    arm_hard_timer(id);
}

void arm_hard_timer(std::uint32_t id) {
    HardTimer &t = g_hard_timers[id];
    const std::uint64_t generation = ++t.generation;
    if (!t.running || !t.handler || !t.compare) return;
    schedule(now() + timer_cycles(t, t.compare), Job{kJobHardTimer, id, static_cast<std::uint32_t>(generation), static_cast<std::uint32_t>(generation >> 32)});
}

void fire_alarm(std::uint64_t key) {
    auto it = g_alarms.find(key);
    if (it == g_alarms.end() || !it->second.active) return;
    const Alarm a = it->second;
    g_alarms.erase(it);
    const std::uint32_t again = call_guest(a.handler, a.arg);
    if (again) {
        const std::uint64_t k = g_next_alarm++;
        g_alarms[k] = Alarm{a.handler, a.arg, true};
        schedule(now() + again, Job{kJobAlarm, static_cast<std::uint32_t>(k), static_cast<std::uint32_t>(k >> 32)});
    }
}

void write_clock(std::uint32_t p, std::uint64_t cycles) {
    write32(p, static_cast<std::uint32_t>(cycles));
    write32(p + 4, static_cast<std::uint32_t>(cycles >> 32));
}

std::uint64_t read_clock(std::uint32_t p) {
    return read32(p) | (static_cast<std::uint64_t>(read32(p + 4)) << 32);
}

void install_sysmem() {
    def("sysmem", 4, "AllocSysMemory", [](Cpu &c) { c.r[2] = alloc(arg(c, 1), static_cast<int>(arg(c, 0)), arg(c, 2)); });
    def("sysmem", 5, "FreeSysMemory", [](Cpu &c) { free(arg(c, 0)); c.r[2] = 0; });
    def("sysmem", 14, "Kprintf", [](Cpu &c) { print(format(c, arg(c, 0), 1)); c.r[2] = 0; });
}

void install_loadcore() {
    def("loadcore", 5, "FlushDcache", [](Cpu &c) { c.r[2] = 0; });
    def("loadcore", 6, "RegisterLibraryEntries", [](Cpu &c) {
        const std::uint32_t table = arg(c, 0);
        char raw[9] = {};
        std::memcpy(raw, ram_ptr(table + 12), 8);
        register_library(raw, table);
        c.r[2] = 0;
    });
    def("loadcore", 7, "ReleaseLibraryEntries", [](Cpu &c) { c.r[2] = 0; });
}

void install_intrman() {
    def("intrman", 4, "RegisterIntrHandler", [](Cpu &c) {
        register_interrupt(arg(c, 0), arg(c, 2), arg(c, 3), arg(c, 1));
        c.r[2] = 0;
    });
    def("intrman", 5, "ReleaseIntrHandler", [](Cpu &c) { release_interrupt(arg(c, 0)); c.r[2] = 0; });
    def("intrman", 6, "EnableIntr", [](Cpu &c) { enable_interrupt(arg(c, 0), true); c.r[2] = 0; });
    def("intrman", 7, "DisableIntr", [](Cpu &c) {
        enable_interrupt(arg(c, 0), false);
        if (arg(c, 1)) write32(arg(c, 1), arg(c, 0));
        c.r[2] = 0;
    });
    def("intrman", 8, "CpuDisableIntr", [](Cpu &c) { interrupt_state(true); c.r[2] = 0; });
    def("intrman", 9, "CpuEnableIntr", [](Cpu &c) { interrupt_state(false); c.r[2] = 0; });
    def("intrman", 17, "CpuSuspendIntr", [](Cpu &c) {
        const bool was = interrupts_suspended();
        if (arg(c, 0)) write32(arg(c, 0), was ? 0u : 1u);
        interrupt_state(true);
        c.r[2] = was ? static_cast<std::uint32_t>(-102) : 0u;
    });
    def("intrman", 18, "CpuResumeIntr", [](Cpu &c) {
        interrupt_state(arg(c, 0) == 0);
        c.r[2] = 0;
    });
    def("intrman", 23, "QueryIntrContext", [](Cpu &c) { c.r[2] = in_interrupt() ? 1u : 0u; });
}

// thbase, the IOP thread manager. The export numbers and names are those of ps2sdk's thread manager
// (iop/system/threadman/src/exports.tab, AFL-2.0): 3 GetThreadmanData, 4 CreateThread ... 41 GetSystemStatusFlag, and from export
// version 1.2 on (iop/system/threadman/include/xthbase.h) 42 GetThreadCurrentPriority, 43 GetSystemTimeLow, 44 ReferSystemStatus,
// 45 ReferThreadRunStatus, 46 GetThreadStackFreeSize, 47 GetThreadmanIdList. Argument layouts, constants and error codes come from
// ps2sdk's thbase.h, xthbase.h, kerr.h and thbase.c; where ps2sdk only has a stub or keeps no such statistics, the comment says so.

// The wait types of ps2sdk thbase.h (TSW_*) for the wait kinds of this kernel.
int sdk_wait_type(WaitKind kind) {
    switch (kind) {
    case kWaitNone: return 0;
    case kWaitSleep: return 1;
    case kWaitDelay: return 2;
    case kWaitSema: return 3;
    case kWaitEvent: return 4;
    default: return 1;  // the waits this kernel uses inside its own libraries (vblank, SIF RPC): a sleep as far as a game can tell
    }
}


void install_thbase() {
    def("thbase", 4, "CreateThread", [](Cpu &c) {
        const std::uint32_t p = arg(c, 0);
        c.r[2] = static_cast<std::uint32_t>(create_thread(read32(p + 8), read32(p + 12), static_cast<int>(read32(p + 16)), c.r[28], read32(p), read32(p + 4)));
    });
    def("thbase", 5, "DeleteThread", [](Cpu &c) {
        Thread *t = thread(static_cast<int>(arg(c, 0)));
        if (!t) { c.r[2] = static_cast<std::uint32_t>(kErrorUnknownThread); return; }
        c.r[2] = delete_thread(t->id) ? 0u : static_cast<std::uint32_t>(-414);
    });
    def("thbase", 6, "StartThread", [](Cpu &c) {
        Thread *t = thread(static_cast<int>(arg(c, 0)));
        if (!t) { c.r[2] = static_cast<std::uint32_t>(kErrorUnknownThread); return; }
        start_thread(t->id, arg(c, 1));
        c.r[2] = 0;
    });
    def("thbase", 8, "ExitThread", [](Cpu &c) {
        Thread *t = current();
        if (!t) return;
        t->context = c;
        t->status = kDormant;
        auto on_exit = std::move(t->on_exit);
        t->on_exit = nullptr;
        if (on_exit) on_exit();
        reschedule();
    });
    def("thbase", 10, "TerminateThread", [](Cpu &c) {
        Thread *t = thread(static_cast<int>(arg(c, 0)));
        if (t && t != current()) {
            t->status = kDormant;
            t->wait = kWaitNone;
        }
        c.r[2] = t ? 0u : static_cast<std::uint32_t>(kErrorUnknownThread);
    });
    def("thbase", 14, "ChangeThreadPriority", [](Cpu &c) {
        Thread *t = thread(static_cast<int>(arg(c, 0)));
        if (!t) { c.r[2] = static_cast<std::uint32_t>(kErrorUnknownThread); return; }
        int prio = static_cast<int>(arg(c, 1));
        if (prio == 0) prio = t->init_priority;
        t->priority = prio;
        reschedule();
        c.r[2] = 0;
    });
    def("thbase", 20, "GetThreadId", [](Cpu &c) { c.r[2] = current() ? static_cast<std::uint32_t>(current()->id) : 0u; });
    def("thbase", 22, "ReferThreadStatus", [](Cpu &c) {
        Thread *t = thread(static_cast<int>(arg(c, 0)));
        const std::uint32_t p = arg(c, 1);
        if (!t) { c.r[2] = static_cast<std::uint32_t>(kErrorUnknownThread); return; }
        if (p) {
            write32(p + 0, t->attr);
            write32(p + 4, t->option);
            write32(p + 8, static_cast<std::uint32_t>(t->status));
            write32(p + 12, t->entry);
            write32(p + 16, t->stack);
            write32(p + 20, t->stack_size);
            write32(p + 24, t->gp);
            write32(p + 28, static_cast<std::uint32_t>(t->init_priority));
            write32(p + 32, static_cast<std::uint32_t>(t->priority));
            write32(p + 36, t->status == kWait ? static_cast<std::uint32_t>(sdk_wait_type(t->wait)) : 0u);
            write32(p + 40, static_cast<std::uint32_t>(t->wait_id));
            write32(p + 44, static_cast<std::uint32_t>(t->wakeups));
        }
        c.r[2] = 0;
    });
    def("thbase", 24, "SleepThread", [](Cpu &c) {
        Thread *t = current();
        c.r[2] = 0;
        if (t && t->wakeups > 0) { --t->wakeups; return; }
        block(c, kWaitSleep, 0);
    });
    def("thbase", 26, "iWakeupThread", [](Cpu &c) {
        Thread *t = thread(static_cast<int>(arg(c, 0)));
        if (!t) { c.r[2] = static_cast<std::uint32_t>(kErrorUnknownThread); return; }
        if (t->status == kWait && t->wait == kWaitSleep) {
            wake(*t, 0);
            reschedule();
        } else {
            ++t->wakeups;
        }
        c.r[2] = 0;
    });
    def("thbase", 33, "DelayThread", [](Cpu &c) {
        Thread *t = current();
        c.r[2] = 0;
        if (!t) return;
        const int id = t->id;
        block(c, kWaitDelay, 0);
        schedule(now() + std::max<std::uint64_t>(1, usec_to_cycles(arg(c, 0))), Job{kJobDelayWake, static_cast<std::uint32_t>(id)});
    });
    def("thbase", 34, "GetSystemTime", [](Cpu &c) { write_clock(arg(c, 0), now()); c.r[2] = 0; });
    def("thbase", 36, "iSetAlarm", [](Cpu &c) {
        const std::uint64_t delay = read_clock(arg(c, 0));
        const std::uint64_t key = g_next_alarm++;
        g_alarms[key] = Alarm{arg(c, 1), arg(c, 2), true};
        schedule(now() + std::max<std::uint64_t>(1, delay), Job{kJobAlarm, static_cast<std::uint32_t>(key), static_cast<std::uint32_t>(key >> 32)});
        c.r[2] = 0;
    });
    auto cancel_alarm = [](Cpu &c) {
        for (auto &[k, a] : g_alarms)
            if (a.handler == arg(c, 0) && a.arg == arg(c, 1)) a.active = false;
        c.r[2] = 0;
    };
    def("thbase", 37, "CancelAlarm", cancel_alarm);
    def("thbase", 38, "iCancelAlarm", cancel_alarm);
    def("thbase", 39, "USec2SysClock", [](Cpu &c) { write_clock(arg(c, 1), usec_to_cycles(arg(c, 0))); c.r[2] = 0; });
    def("thbase", 40, "SysClock2USec", [](Cpu &c) {
        const std::uint64_t usec = read_clock(arg(c, 0)) * 1000u / 36864u;
        write32(arg(c, 1), static_cast<std::uint32_t>(usec / 1000000u));
        write32(arg(c, 2), static_cast<std::uint32_t>(usec % 1000000u));
        c.r[2] = 0;
    });
}

void install_thsemap() {
    def("thsemap", 4, "CreateSema", [](Cpu &c) {
        const std::uint32_t p = arg(c, 0);
        const int id = g_next_object++;
        g_semas[id] = Sema{static_cast<int>(read32(p + 8)), static_cast<int>(read32(p + 12)), read32(p), read32(p + 4), {}};
        c.r[2] = static_cast<std::uint32_t>(id);
    });
    def("thsemap", 5, "DeleteSema", [](Cpu &c) {
        auto it = g_semas.find(static_cast<int>(arg(c, 0)));
        if (it == g_semas.end()) { c.r[2] = static_cast<std::uint32_t>(kErrorUnknownSema); return; }
        for (int t : it->second.waiters)
            if (Thread *th = thread(t)) wake(*th, static_cast<std::uint32_t>(-425));
        g_semas.erase(it);
        reschedule();
        c.r[2] = 0;
    });
    def("thsemap", 6, "SignalSema", [](Cpu &c) { signal_sema(c, static_cast<int>(arg(c, 0)), false); });
    def("thsemap", 7, "iSignalSema", [](Cpu &c) { signal_sema(c, static_cast<int>(arg(c, 0)), true); });
    def("thsemap", 8, "WaitSema", [](Cpu &c) {
        auto it = g_semas.find(static_cast<int>(arg(c, 0)));
        if (it == g_semas.end()) { c.r[2] = static_cast<std::uint32_t>(kErrorUnknownSema); return; }
        c.r[2] = 0;
        if (it->second.count > 0) { --it->second.count; return; }
        it->second.waiters.push_back(current() ? current()->id : 0);
        block(c, kWaitSema, it->first);
    });
}

void install_thevent() {
    def("thevent", 4, "CreateEventFlag", [](Cpu &c) {
        const std::uint32_t p = arg(c, 0);
        const int id = g_next_object++;
        g_events[id] = EventFlag{read32(p + 8), read32(p), read32(p + 4), {}};
        c.r[2] = static_cast<std::uint32_t>(id);
    });
    def("thevent", 5, "DeleteEventFlag", [](Cpu &c) {
        auto it = g_events.find(static_cast<int>(arg(c, 0)));
        if (it == g_events.end()) { c.r[2] = static_cast<std::uint32_t>(kErrorUnknownEvent); return; }
        for (int t : it->second.waiters)
            if (Thread *th = thread(t)) wake(*th, static_cast<std::uint32_t>(-425));
        g_events.erase(it);
        c.r[2] = 0;
    });
    def("thevent", 6, "SetEventFlag", [](Cpu &c) { set_event(c, static_cast<int>(arg(c, 0)), arg(c, 1), false); });
    def("thevent", 7, "iSetEventFlag", [](Cpu &c) { set_event(c, static_cast<int>(arg(c, 0)), arg(c, 1), true); });
    auto clear = [](Cpu &c) {
        auto it = g_events.find(static_cast<int>(arg(c, 0)));
        if (it == g_events.end()) { c.r[2] = static_cast<std::uint32_t>(kErrorUnknownEvent); return; }
        it->second.bits &= arg(c, 1);
        c.r[2] = 0;
    };
    def("thevent", 8, "ClearEventFlag", clear);
    def("thevent", 9, "iClearEventFlag", clear);
    def("thevent", 10, "WaitEventFlag", [](Cpu &c) {
        auto it = g_events.find(static_cast<int>(arg(c, 0)));
        if (it == g_events.end()) { c.r[2] = static_cast<std::uint32_t>(kErrorUnknownEvent); return; }
        EventFlag &e = it->second;
        c.r[2] = 0;
        if (event_matches(e, arg(c, 1), arg(c, 2))) {
            event_take(e, arg(c, 1), arg(c, 2), arg(c, 3));
            return;
        }
        Thread *t = current();
        if (!t) return;
        t->event_bits = arg(c, 1);
        t->event_mode = arg(c, 2);
        t->event_result = arg(c, 3);
        e.waiters.push_back(t->id);
        block(c, kWaitEvent, it->first);
    });
    def("thevent", 13, "ReferEventFlagStatus", [](Cpu &c) {
        auto it = g_events.find(static_cast<int>(arg(c, 0)));
        if (it == g_events.end()) { c.r[2] = static_cast<std::uint32_t>(kErrorUnknownEvent); return; }
        const std::uint32_t p = arg(c, 1);
        write32(p + 0, it->second.attr);
        write32(p + 4, it->second.option);
        write32(p + 8, 0);
        write32(p + 12, it->second.bits);
        write32(p + 16, static_cast<std::uint32_t>(it->second.waiters.size()));
        c.r[2] = 0;
    });
}

void install_sysclib() {
    def("sysclib", 8, "look_ctype_table", [](Cpu &c) {
        const int ch = static_cast<int>(arg(c, 0) & 0xFF);
        std::uint32_t t = 0;
        if (std::isupper(ch)) t |= 1;
        if (std::islower(ch)) t |= 2;
        if (std::isdigit(ch)) t |= 4;
        if (std::isspace(ch)) t |= 8;
        if (std::ispunct(ch)) t |= 16;
        if (std::iscntrl(ch)) t |= 32;
        if (std::isxdigit(ch)) t |= 64;
        c.r[2] = t;
    });
    def("sysclib", 11, "memcmp", [](Cpu &c) {
        const auto left = arg(c, 0), right = arg(c, 1), count = arg(c, 2);
        if (std::uint64_t{phys(left)} + count <= 0x00800000u &&
            std::uint64_t{phys(right)} + count <= 0x00800000u) {
            c.r[2] = static_cast<std::uint32_t>(native_memory::compare({g_ram, kRamSize},
                phys(left) & (kRamSize - 1), phys(right) & (kRamSize - 1), count));
            return;
        }
        for (std::uint32_t i = 0; i < arg(c, 2); ++i) {
            const int d = read8(arg(c, 0) + i) - read8(arg(c, 1) + i);
            if (d) { c.r[2] = static_cast<std::uint32_t>(d); return; }
        }
        c.r[2] = 0;
    });
    // The fast path's bounds are worked out in 64 bits (a size near 4 GiB wrapped the 32-bit sum and passed). The byte loop goes
    // through write8, which stays inside the memory; more than the whole memory is cut to 2 MiB so it cannot run for minutes.
    auto copy = [](std::uint32_t dst, std::uint32_t src, std::uint32_t n) {
        if (std::uint64_t{phys(dst)} + n <= kRamSize && std::uint64_t{phys(src)} + n <= kRamSize) { std::memmove(ram_ptr(dst), ram_ptr(src), n); return; }
        if (n > kRamSize) { bad_span("sysclib memcpy", dst, n, "cut to 2 MiB"); n = kRamSize; }
        if (dst < src) for (std::uint32_t i = 0; i < n; ++i) write8(dst + i, read8(src + i));
        else for (std::uint32_t i = n; i-- > 0;) write8(dst + i, read8(src + i));
    };
    def("sysclib", 12, "memcpy", [copy](Cpu &c) { watch_copy("memcpy", arg(c, 0), arg(c, 1), arg(c, 2), c.r[31]); copy(arg(c, 0), arg(c, 1), arg(c, 2)); c.r[2] = arg(c, 0); });
    def("sysclib", 14, "memset", [](Cpu &c) {
        watch_copy("memset", arg(c, 0), arg(c, 1), arg(c, 2), c.r[31]);
        if (std::uint64_t{phys(arg(c, 0))} + arg(c, 2) <= kRamSize) std::memset(ram_ptr(arg(c, 0)), static_cast<int>(arg(c, 1) & 0xFF), arg(c, 2));
        else {
            std::uint32_t n = arg(c, 2);
            if (n > kRamSize) { bad_span("sysclib memset", arg(c, 0), n, "cut to 2 MiB"); n = kRamSize; }
            for (std::uint32_t i = 0; i < n; ++i) write8(arg(c, 0) + i, static_cast<std::uint8_t>(arg(c, 1)));
        }
        c.r[2] = arg(c, 0);
    });
    def("sysclib", 17, "bzero", [](Cpu &c) { fill_ram("sysclib bzero", arg(c, 0), 0, arg(c, 1)); });
    def("sysclib", 19, "sprintf", [](Cpu &c) {
        const std::string s = format(c, arg(c, 1), 2);
        put_ram("sysclib sprintf", arg(c, 0), s.c_str(), s.size() + 1);
        c.r[2] = static_cast<std::uint32_t>(s.size());
    });
    def("sysclib", 20, "strcat", [](Cpu &c) {
        const auto length = native_memory::find({g_ram, kRamSize}, phys(arg(c, 0)) & (kRamSize - 1), 4096, 0);
        copy_ram_string("sysclib strcat", arg(c, 0) + static_cast<std::uint32_t>(length), arg(c, 1));
        c.r[2] = arg(c, 0);
    });
    def("sysclib", 23, "strcpy", [](Cpu &c) {
        copy_ram_string("sysclib strcpy", arg(c, 0), arg(c, 1));
        c.r[2] = arg(c, 0);
    });
    def("sysclib", 27, "strlen", [](Cpu &c) {
        c.r[2] = static_cast<std::uint32_t>(native_memory::find({g_ram, kRamSize},
            phys(arg(c, 0)) & (kRamSize - 1), 65536, 0));
    });
    def("sysclib", 29, "strncmp", [](Cpu &c) {
        c.r[2] = static_cast<std::uint32_t>(native_memory::compare_strings({g_ram, kRamSize},
            phys(arg(c, 0)) & (kRamSize - 1), phys(arg(c, 1)) & (kRamSize - 1),
            std::min<std::uint32_t>(arg(c, 2), 4096)));
    });
    def("sysclib", 30, "strncpy", [](Cpu &c) {
        const auto dst = arg(c, 0), src = arg(c, 1);
        std::uint32_t n = arg(c, 2);
        if (n > kRamSize) { bad_span("sysclib strncpy", dst, n, "cut to 2 MiB"); n = kRamSize; }
        // Only the first n source bytes can reach the capped destination. RAM
        // scans have no side effects, so a larger requested limit needs no read.
        const auto length = native_memory::find({g_ram, kRamSize}, phys(src) & (kRamSize - 1), n, 0);
        if (!g_watch_hi && std::uint64_t{phys(dst)} + n <= 0x00800000u &&
            ram_fits(dst, n) && ram_fits(src, length)) {
            std::memmove(ram_ptr(dst), ram_ptr(src), length);
            std::memset(ram_ptr(dst) + length, 0, n - length);
        } else {
            // Keep watched/MMIO stores and wrapped overlap on the original
            // snapshot route. Unlike strcpy, strncpy has always used write8.
            const std::string snapshot = ram_string(src, n);
            for (std::uint32_t i = 0; i < n; ++i)
                write8(dst + i, i < snapshot.size() ? static_cast<std::uint8_t>(snapshot[i]) : 0);
        }
        c.r[2] = dst;
    });
    def("sysclib", 36, "strtol", [](Cpu &c) {
        const std::string s = ram_string(arg(c, 0), 256);
        char *end = nullptr;
        const long long v = std::strtoll(s.c_str(), &end, static_cast<int>(arg(c, 2)));
        if (arg(c, 1)) write32(arg(c, 1), arg(c, 0) + static_cast<std::uint32_t>(end - s.c_str()));
        c.r[2] = static_cast<std::uint32_t>(v);
    });
}

void install_stdio() {
    def("stdio", 4, "printf", [](Cpu &c) {
        const std::string s = format(c, arg(c, 0), 1);
        print(s);
        c.r[2] = static_cast<std::uint32_t>(s.size());
    });
}

void install_vblank() {
    def("vblank", 4, "WaitVblankStart", [](Cpu &c) {
        c.r[2] = 0;
        if (!current()) return;
        g_vblank_start_waiters.push_back(current()->id);
        block(c, kWaitVblank, 0);
    });
    def("vblank", 5, "WaitVblankEnd", [](Cpu &c) {
        c.r[2] = 0;
        if (!current()) return;
        g_vblank_end_waiters.push_back(current()->id);
        block(c, kWaitVblank, 1);
    });
}

void install_timrman() {
    def("timrman", 4, "AllocHardTimer", [](Cpu &c) {
        TimerAllocation &t = g_timer_allocations[g_next_hard_timer];
        t.source = arg(c, 0);
        t.prescale = arg(c, 2);
        t.line = arg(c, 1) == 16 ? 4 + (g_irq_timers_16++ % 3) : 14 + (g_irq_timers_32++ % 3);
        c.r[2] = g_next_hard_timer++;
    });
    def("timrman", 6, "FreeHardTimer", [](Cpu &c) { c.r[2] = 0; });
    def("timrman", 20, "SetTimerHandler", [](Cpu &c) {
        HardTimer &t = g_hard_timers[arg(c, 0)];
        t.compare = arg(c, 1);
        t.handler = arg(c, 2);
        t.common = arg(c, 3);
        if (t.running) arm_hard_timer(arg(c, 0));
        c.r[2] = 0;
    });
    def("timrman", 22, "SetupHardTimer", [](Cpu &c) {
        HardTimer &t = g_hard_timers[arg(c, 0)];
        t.source = arg(c, 1);
        t.prescale = arg(c, 3);
        c.r[2] = 0;
    });
    def("timrman", 23, "StartHardTimer", [](Cpu &c) {
        g_hard_timers[arg(c, 0)].running = true;
        arm_hard_timer(arg(c, 0));
        c.r[2] = 0;
    });
    def("timrman", 24, "StopHardTimer", [](Cpu &c) {
        HardTimer &t = g_hard_timers[arg(c, 0)];
        t.running = false;
        ++t.generation;
        c.r[2] = 0;
    });
}

std::uint32_t dma_register(std::uint32_t ch, std::uint32_t reg) {
    return (ch < 7 ? 0x1F801080u + ch * 0x10u : 0x1F801500u + (ch - 7) * 0x10u) + reg * 4u;
}

std::uint32_t g_dma_direction[16];

void install_dmacman() {
    def("dmacman", 28, "sceSetSliceDMA", [](Cpu &c) {
        const std::uint32_t ch = arg(c, 0) & 15u;
        write32(dma_register(ch, 0), arg(c, 1));
        write32(dma_register(ch, 1), (arg(c, 3) << 16) | (arg(c, 2) & 0xFFFFu));
        g_dma_direction[ch] = arg(c, 4);
        c.r[2] = 1;
    });
    def("dmacman", 32, "sceStartDMA", [](Cpu &c) {
        const std::uint32_t ch = arg(c, 0) & 15u;
        write32(dma_register(ch, 2), 0x01000200u | (g_dma_direction[ch] & 1u));
        c.r[2] = 1;
    });
    def("dmacman", 33, "sceSetDMAPriority", [](Cpu &c) { c.r[2] = 1; });
    def("dmacman", 34, "sceEnableDMAChannel", [](Cpu &c) { c.r[2] = 1; });
    def("dmacman", 35, "sceDisableDMAChannel", [](Cpu &c) { c.r[2] = 1; });
}

void install_misc() {
    for (std::uint32_t i : {4u, 5u}) def("secrman", i, "secrman", [](Cpu &c) { c.r[2] = 0; });
    def("secrman", 6, "SecrAuthCard", [](Cpu &c) { c.r[2] = 1; });
}

}

void vblank_edge(bool start) {
    auto &waiters = start ? g_vblank_start_waiters : g_vblank_end_waiters;
    for (int id : waiters)
        if (Thread *t = thread(id)) wake(*t, 0);
    if (!waiters.empty()) reschedule();
    waiters.clear();
}

void install_libraries() {
    g_semas.clear();
    g_events.clear();
    g_vblank_start_waiters.clear();
    g_vblank_end_waiters.clear();
    g_alarms.clear();
    g_hard_timers.clear();
    g_timer_allocations.clear();
    g_irq_timers_16 = g_irq_timers_32 = 0;
    g_next_object = 1;
    g_next_alarm = 1;
    g_next_hard_timer = 1;
    register_job(kJobHardTimer, [](const Job &j) { fire_hard_timer(j.a, j.b | (static_cast<std::uint64_t>(j.c) << 32)); });
    register_job(kJobAlarm, [](const Job &j) { fire_alarm(j.a | (static_cast<std::uint64_t>(j.b) << 32)); });
    register_job(kJobDelayWake, [](const Job &j) {
        Thread *th = thread(static_cast<int>(j.a));
        if (th && th->wait == kWaitDelay) wake(*th, 0);
    });
    install_sysmem();
    install_loadcore();
    install_intrman();
    install_thbase();
    install_thsemap();
    install_thevent();
    install_sysclib();
    install_stdio();
    install_vblank();
    install_timrman();
    install_dmacman();
    install_misc();
}

void libs_state(ps2::state::Stream &s) {
    s.tag("ioplibs");
    s.map(g_semas, [&s](Sema &v) {
        s.pod(v.count);
        s.pod(v.max);
        s.pod(v.attr);
        s.pod(v.option);
        s.deque(v.waiters);
    });
    s.map(g_events, [&s](EventFlag &v) {
        s.pod(v.bits);
        s.pod(v.attr);
        s.pod(v.option);
        s.deque(v.waiters);
    });
    // Retail saves have four empty object maps here (mailboxes, fixed and variable pools, heaps).
    for (unsigned map = 0; map < 4; ++map) s.count(0, 0);
    s.count(0, 0);  // retail modules install no IOP VBlank handlers
    s.vec(g_vblank_start_waiters);
    s.vec(g_vblank_end_waiters);
    s.map(g_alarms);
    s.map(g_hard_timers);
    s.pod(g_next_alarm);
    s.pod(g_next_object);
    std::uint64_t rotate_order = 1ull << 40;  // reserved in the retail save layout
    s.pod(rotate_order);
    std::uint32_t strtok_next = 0;  // reserved in the retail save layout
    s.pod(strtok_next);
    s.pod(g_next_hard_timer);
    s.pod(g_dma_direction);
    s.map(g_timer_allocations);
    s.pod(g_irq_timers_16);
    s.pod(g_irq_timers_32);
}

}

namespace ps2::iop {

void vblank(bool start) {
    hw::raise_interrupt(start ? 0u : 11u);
    kernel::vblank_edge(start);
}

}
