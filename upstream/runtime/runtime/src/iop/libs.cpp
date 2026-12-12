#include "kernel.hpp"

#include "hw.hpp"

#include "ps2/state.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <vector>

namespace ps2::iop {

// The first few are said with what was done about them, so a game that does it in a loop does not flood the log.
void bad_span(const char *what, std::uint32_t address, std::uint64_t size, const char *outcome) {
    static std::atomic<unsigned> said{0};
    const unsigned n = said.fetch_add(1, std::memory_order_relaxed);
    if (n < 8)
        std::fprintf(stderr, "[iop] %s: 0x%08X size 0x%llX reaches past the end of memory, %s%s\n", what, address,
                     static_cast<unsigned long long>(size), outcome, n == 7 ? " (further ones are not shown)" : "");
}

void put_ram(const char *what, std::uint32_t dst, const void *data, std::size_t n) {
    if (!ram_fits(dst, n)) bad_span(what, dst, n, "written round to the start");
    copy_to_iop_ram(dst, static_cast<const std::uint8_t *>(data), n);
}

}

namespace ps2::iop::kernel {

namespace {

constexpr int kErrorUnknownThread = -407;
constexpr int kErrorUnknownSema = -408;
constexpr int kErrorUnknownEvent = -409;

void copy_ram_string(const char *what, std::uint32_t dst, std::uint32_t src) {
    const auto length = ram_string_length(src, 4096);
    if (ram_fits(src, length) && ram_fits(dst, length + 1)) {
        // The old temporary captured the source before any destination store.
        // One memmove preserves that snapshot even for overlapping RAM aliases;
        // the terminator is written afterwards, including at the 4096-byte cap.
        std::memmove(ram_ptr(dst), ram_ptr(src), length);
        ram_ptr(dst)[length] = 0;
        return;
    }
    // Wrapped source/destination ranges need a snapshot across both pieces.
    const std::string snapshot = ram_bytes(src, length);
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
std::array<std::vector<int>, 2> g_vblank_waiters;
std::map<std::uint64_t, Alarm> g_alarms;
std::uint64_t g_next_alarm = 1;
int g_next_object = 1;
std::uint32_t g_next_hard_timer = 1;

Thread *target_thread(Cpu &c) {
    auto *t = thread(static_cast<int>(arg(c, 0)));
    c.r[2] = t ? 0u : static_cast<std::uint32_t>(kErrorUnknownThread);
    return t;
}

template<class T>
T *object(Cpu &c, std::map<int, T> &objects, int missing) {
    const auto it = objects.find(static_cast<int>(arg(c, 0)));
    c.r[2] = it == objects.end() ? static_cast<std::uint32_t>(missing) : 0u;
    return it == objects.end() ? nullptr : &it->second;
}

// Only publish a waiter after block accepted the call. A guest interrupt
// handler can run with a current thread but cannot put it to sleep.
Thread *queue_wait(Cpu &c, WaitKind kind, int id, auto &queue) {
    block(c, kind, id);
    Thread *t = current();
    if (!t || in_interrupt() || !t->waiting(kind, id)) return nullptr;
    queue.push_back(t->id);
    return t;
}

void unlink_waiter(const Thread &t) {
    if (t.status != kWait) return;
    if (t.wait == kWaitSema) {
        if (auto it = g_semas.find(t.wait_id); it != g_semas.end()) std::erase(it->second.waiters, t.id);
    } else if (t.wait == kWaitEvent) {
        if (auto it = g_events.find(t.wait_id); it != g_events.end()) std::erase(it->second.waiters, t.id);
    } else if (t.wait == kWaitVblank && (t.wait_id == 0 || t.wait_id == 1)) {
        std::erase(g_vblank_waiters[t.wait_id], t.id);
    }
}

// Saved queues can still contain IDs of terminated or restarted threads.
Thread *waiter(int tid, WaitKind kind, int id) {
    auto *t = tid ? thread(tid) : nullptr;
    return t && t->waiting(kind, id) ? t : nullptr;
}

void delete_object(Cpu &c, auto &objects, WaitKind kind, int missing) {
    auto entry = objects.extract(static_cast<int>(arg(c, 0)));
    c.r[2] = entry ? 0u : static_cast<std::uint32_t>(missing);
    if (!entry) return;
    for (int tid : entry.mapped().waiters)
        if (Thread *t = waiter(tid, kind, entry.key())) wake(*t, static_cast<std::uint32_t>(-425));
    if (kind == kWaitSema) reschedule();
}

// wake() makes the thread ready and requests a switch. The kernel defers
// the switch while in an interrupt, so both export variants share a handler.
constexpr auto signal_sema = [](Cpu &c) {
    auto *s = object(c, g_semas, kErrorUnknownSema);
    if (!s) return;
    while (!s->waiters.empty()) {
        Thread *t = waiter(s->waiters.front(), kWaitSema, static_cast<int>(arg(c, 0)));
        s->waiters.pop_front();
        if (t) return wake(*t, 0);
    }
    if (s->count < s->max || s->max <= 0) ++s->count;
};

bool take_event(EventFlag &e, std::uint32_t bits, std::uint32_t mode, std::uint32_t result_ptr) {
    if ((mode & 1u) ? !(e.bits & bits) : (e.bits & bits) != bits) return false;
    if (result_ptr) write32(result_ptr, e.bits);
    if (mode & 0x10u) e.bits &= ~bits;
    if (mode & 0x20u) e.bits = 0;
    return true;
}

constexpr auto set_event = [](Cpu &c) {
    auto *e = object(c, g_events, kErrorUnknownEvent);
    if (!e) return;
    e->bits |= arg(c, 1);
    std::erase_if(e->waiters, [&](int tid) {
        Thread *t = waiter(tid, kWaitEvent, static_cast<int>(arg(c, 0)));
        if (!t) return true;
        if (!take_event(*e, t->event_bits, t->event_mode, t->event_result)) return false;
        wake(*t, 0);
        return true;
    });
};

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

void arm_alarm(Alarm alarm, std::uint64_t delay) {
    const auto key = g_next_alarm++;
    g_alarms.emplace(key, alarm);
    schedule(now() + std::max<std::uint64_t>(1, delay),
             Job{kJobAlarm, static_cast<std::uint32_t>(key), static_cast<std::uint32_t>(key >> 32)});
}

void fire_alarm(std::uint64_t key) {
    auto entry = g_alarms.extract(key);
    if (!entry || !entry.mapped().active) return;
    const auto &alarm = entry.mapped();
    if (const auto again = call_guest(alarm.handler, alarm.arg)) arm_alarm(alarm, again);
}

// Preserve guest word stores, including watchpoints and MMIO.
void write_words(std::uint32_t p, auto... words) {
    for (auto value : {static_cast<std::uint32_t>(words)...}) {
        write32(p, value);
        p += 4;
    }
}

void write_clock(std::uint32_t p, std::uint64_t cycles) {
    write_words(p, cycles, cycles >> 32);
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
    def("loadcore", 5, "FlushDcache", fixed_result<0>);
    def("loadcore", 6, "RegisterLibraryEntries", [](Cpu &c) {
        const std::uint32_t table = arg(c, 0);
        register_library(ram_string(table + 12, 8), table);
        c.r[2] = 0;
    });
    def("loadcore", 7, "ReleaseLibraryEntries", fixed_result<0>);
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

// ps2sdk thbase.h (AFL-2.0) TSW_* values match WaitKind through EVENT.
// Internal waits such as VBlank and RPC appear as sleep to the guest.
int sdk_wait_type(WaitKind kind) {
    return kind <= kWaitEvent ? kind : kWaitSleep;
}

void install_thbase() {
    def("thbase", 4, "CreateThread", [](Cpu &c) {
        const std::uint32_t p = arg(c, 0);
        c.r[2] = static_cast<std::uint32_t>(create_thread(read32(p + 8), read32(p + 12), static_cast<int>(read32(p + 16)), c.r[28], read32(p), read32(p + 4)));
    });
    def("thbase", 5, "DeleteThread", [](Cpu &c) {
        if (auto *t = target_thread(c); t && !delete_thread(t->id)) c.r[2] = static_cast<std::uint32_t>(-414);
    });
    def("thbase", 6, "StartThread", [](Cpu &c) {
        if (auto *t = target_thread(c)) {
            unlink_waiter(*t);
            start_thread(t->id, arg(c, 1));
        }
    });
    def("thbase", 8, "ExitThread", exit_thread);
    def("thbase", 10, "TerminateThread", [](Cpu &c) {
        if (auto *t = target_thread(c); t && t != current()) {
            unlink_waiter(*t);
            t->status = kDormant;
            t->wait = kWaitNone;
        }
    });
    def("thbase", 14, "ChangeThreadPriority", [](Cpu &c) {
        if (auto *t = target_thread(c)) {
            const int prio = static_cast<int>(arg(c, 1));
            t->priority = prio ? prio : t->init_priority;
            reschedule();
        }
    });
    def("thbase", 20, "GetThreadId", [](Cpu &c) { c.r[2] = current() ? static_cast<std::uint32_t>(current()->id) : 0u; });
    def("thbase", 22, "ReferThreadStatus", [](Cpu &c) {
        if (auto *t = target_thread(c); t && arg(c, 1))
            write_words(arg(c, 1), t->attr, t->option, t->status, t->entry, t->stack, t->stack_size, t->gp,
                        t->init_priority, t->priority, t->status == kWait ? sdk_wait_type(t->wait) : 0, t->wait_id, t->wakeups);
    });
    def("thbase", 24, "SleepThread", [](Cpu &c) {
        Thread *t = current();
        c.r[2] = 0;
        if (t && t->wakeups > 0) { --t->wakeups; return; }
        block(c, kWaitSleep, 0);
    });
    def("thbase", 26, "iWakeupThread", [](Cpu &c) {
        if (auto *t = target_thread(c)) {
            if (t->waiting(kWaitSleep)) wake(*t, 0);
            else ++t->wakeups;
        }
    });
    def("thbase", 33, "DelayThread", [](Cpu &c) {
        c.r[2] = 0;
        Thread *t = current();
        if (!t || in_interrupt()) return;
        block(c, kWaitDelay, 0);
        // ready() assigns a fresh order on every restart. A pending delay
        // belongs only to the execution that scheduled it.
        const Job job{kJobDelayWake, static_cast<std::uint32_t>(t->id), static_cast<std::uint32_t>(t->order),
                      static_cast<std::uint32_t>(t->order >> 32)};
        schedule(now() + std::max<std::uint64_t>(1, usec_to_cycles(arg(c, 0))), job);
    });
    def("thbase", 34, "GetSystemTime", [](Cpu &c) { write_clock(arg(c, 0), now()); c.r[2] = 0; });
    def("thbase", 36, "iSetAlarm", [](Cpu &c) {
        const auto delay = read_clock(arg(c, 0));
        arm_alarm({arg(c, 1), arg(c, 2), true}, delay);
        c.r[2] = 0;
    });
    auto cancel_alarm = [](Cpu &c) {
        // Queued deliveries are keyed, so cancellation leaves no stale map
        // entries to scan or serialize. A pending job simply misses its key.
        std::erase_if(g_alarms, [&](const auto &entry) {
            return entry.second.handler == arg(c, 0) && entry.second.arg == arg(c, 1);
        });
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
    def("thsemap", 5, "DeleteSema", [](Cpu &c) { delete_object(c, g_semas, kWaitSema, kErrorUnknownSema); });
    def("thsemap", 6, "SignalSema", signal_sema);
    def("thsemap", 7, "iSignalSema", signal_sema);
    def("thsemap", 8, "WaitSema", [](Cpu &c) {
        if (auto *s = object(c, g_semas, kErrorUnknownSema)) {
            if (s->count > 0) --s->count;
            else queue_wait(c, kWaitSema, static_cast<int>(arg(c, 0)), s->waiters);
        }
    });
}

void install_thevent() {
    def("thevent", 4, "CreateEventFlag", [](Cpu &c) {
        const std::uint32_t p = arg(c, 0);
        const int id = g_next_object++;
        g_events[id] = EventFlag{read32(p + 8), read32(p), read32(p + 4), {}};
        c.r[2] = static_cast<std::uint32_t>(id);
    });
    def("thevent", 5, "DeleteEventFlag", [](Cpu &c) { delete_object(c, g_events, kWaitEvent, kErrorUnknownEvent); });
    def("thevent", 6, "SetEventFlag", set_event);
    def("thevent", 7, "iSetEventFlag", set_event);
    auto clear = [](Cpu &c) {
        if (auto *e = object(c, g_events, kErrorUnknownEvent)) e->bits &= arg(c, 1);
    };
    def("thevent", 8, "ClearEventFlag", clear);
    def("thevent", 9, "iClearEventFlag", clear);
    def("thevent", 10, "WaitEventFlag", [](Cpu &c) {
        auto *e = object(c, g_events, kErrorUnknownEvent);
        if (!e || take_event(*e, arg(c, 1), arg(c, 2), arg(c, 3))) return;
        if (auto *t = queue_wait(c, kWaitEvent, static_cast<int>(arg(c, 0)), e->waiters)) {
            t->event_bits = arg(c, 1);
            t->event_mode = arg(c, 2);
            t->event_result = arg(c, 3);
        }
    });
    def("thevent", 13, "ReferEventFlagStatus", [](Cpu &c) {
        if (auto *e = object(c, g_events, kErrorUnknownEvent))
            write_words(arg(c, 1), e->attr, e->option, 0, e->bits, e->waiters.size());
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
                ram_offset(left), ram_offset(right), count));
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
    def("sysclib", 17, "bzero", [](Cpu &c) {
        const auto dst = arg(c, 0), size = arg(c, 1);
        if (!ram_fits(dst, size)) bad_span("sysclib bzero", dst, size, "written round to the start");
        ram_chunks(dst, std::min(size, kRamSize), [](auto *out, auto n) { std::memset(out, 0, n); });
    });
    def("sysclib", 19, "sprintf", [](Cpu &c) {
        const std::string s = format(c, arg(c, 1), 2);
        put_ram("sysclib sprintf", arg(c, 0), s.c_str(), s.size() + 1);
        c.r[2] = static_cast<std::uint32_t>(s.size());
    });
    def("sysclib", 20, "strcat", [](Cpu &c) {
        const auto length = ram_string_length(arg(c, 0), 4096);
        copy_ram_string("sysclib strcat", arg(c, 0) + static_cast<std::uint32_t>(length), arg(c, 1));
        c.r[2] = arg(c, 0);
    });
    def("sysclib", 23, "strcpy", [](Cpu &c) {
        copy_ram_string("sysclib strcpy", arg(c, 0), arg(c, 1));
        c.r[2] = arg(c, 0);
    });
    def("sysclib", 27, "strlen", [](Cpu &c) {
        c.r[2] = static_cast<std::uint32_t>(ram_string_length(arg(c, 0), 65536));
    });
    def("sysclib", 29, "strncmp", [](Cpu &c) {
        c.r[2] = static_cast<std::uint32_t>(native_memory::compare_strings({g_ram, kRamSize},
            ram_offset(arg(c, 0)), ram_offset(arg(c, 1)),
            std::min<std::uint32_t>(arg(c, 2), 4096)));
    });
    def("sysclib", 30, "strncpy", [](Cpu &c) {
        const auto dst = arg(c, 0), src = arg(c, 1);
        std::uint32_t n = arg(c, 2);
        if (n > kRamSize) { bad_span("sysclib strncpy", dst, n, "cut to 2 MiB"); n = kRamSize; }
        // Only the first n source bytes can reach the capped destination. RAM
        // scans have no side effects, so a larger requested limit needs no read.
        const auto length = ram_string_length(src, n);
        if (!g_watch_hi && std::uint64_t{phys(dst)} + n <= 0x00800000u &&
            ram_fits(dst, n) && ram_fits(src, length)) {
            std::memmove(ram_ptr(dst), ram_ptr(src), length);
            std::memset(ram_ptr(dst) + length, 0, n - length);
        } else {
            // Keep watched/MMIO stores and wrapped overlap on the original
            // snapshot route. Unlike strcpy, strncpy has always used write8.
            const std::string snapshot = ram_bytes(src, length);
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
    auto wait = [](Cpu &c, int edge) {
        c.r[2] = 0;
        queue_wait(c, kWaitVblank, edge, g_vblank_waiters[edge]);
    };
    def("vblank", 4, "WaitVblankStart", [wait](Cpu &c) { wait(c, 0); });
    def("vblank", 5, "WaitVblankEnd", [wait](Cpu &c) { wait(c, 1); });
}

void install_timrman() {
    def("timrman", 4, "AllocHardTimer", [](Cpu &c) {
        TimerAllocation &t = g_timer_allocations[g_next_hard_timer];
        t.source = arg(c, 0);
        t.prescale = arg(c, 2);
        t.line = arg(c, 1) == 16 ? 4 + (g_irq_timers_16++ % 3) : 14 + (g_irq_timers_32++ % 3);
        c.r[2] = g_next_hard_timer++;
    });
    def("timrman", 6, "FreeHardTimer", [](Cpu &c) {
        g_hard_timers.erase(arg(c, 0));
        g_timer_allocations.erase(arg(c, 0));
        c.r[2] = 0;
    });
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
    def("dmacman", 33, "sceSetDMAPriority", fixed_result<1>);
    def("dmacman", 34, "sceEnableDMAChannel", fixed_result<1>);
    def("dmacman", 35, "sceDisableDMAChannel", fixed_result<1>);
}

void install_misc() {
    for (std::uint32_t i : {4u, 5u}) def("secrman", i, "secrman", fixed_result<0>);
    def("secrman", 6, "SecrAuthCard", fixed_result<1>);
}

}

void vblank_edge(bool start) {
    const int edge = start ? 0 : 1;
    auto &waiters = g_vblank_waiters[edge];
    for (int id : waiters)
        if (Thread *t = waiter(id, kWaitVblank, edge)) wake(*t, 0);
    if (!waiters.empty()) reschedule();
    waiters.clear();
}

void install_libraries() {
    g_semas.clear();
    g_events.clear();
    for (auto &queue : g_vblank_waiters) queue.clear();
    std::fill_n(g_dma_direction, std::size(g_dma_direction), 0u);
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
        auto *t = waiter(static_cast<int>(j.a), kWaitDelay, 0);
        const auto order = j.b | (std::uint64_t{j.c} << 32);
        if (t && (!order || order == t->order)) wake(*t, 0);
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
        s.fields(v.count, v.max, v.attr, v.option);
        s.deque(v.waiters);
    });
    s.map(g_events, [&s](EventFlag &v) {
        s.fields(v.bits, v.attr, v.option);
        s.deque(v.waiters);
    });
    // Retail saves have four empty object maps here (mailboxes, fixed and variable pools, heaps).
    for (unsigned map = 0; map < 4; ++map) s.count(0, 0);
    s.count(0, 0);  // retail modules install no IOP VBlank handlers
    for (auto &queue : g_vblank_waiters) s.vec(queue);
    s.map(g_alarms);
    s.map(g_hard_timers);
    s.fields(g_next_alarm, g_next_object);
    std::uint64_t rotate_order = 1ull << 40;  // reserved in the retail save layout
    s.pod(rotate_order);
    std::uint32_t strtok_next = 0;  // reserved in the retail save layout
    s.fields(strtok_next, g_next_hard_timer, g_dma_direction);
    s.map(g_timer_allocations);
    s.fields(g_irq_timers_16, g_irq_timers_32);
}

}

namespace ps2::iop {

void vblank(bool start) {
    hw::raise_interrupt(start ? 0u : 11u);
    kernel::vblank_edge(start);
}

}
