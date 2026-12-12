#pragma once

#include "iop.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ps2::state {
class Stream;
}
namespace ps2::disc { struct NativeRead; }

namespace ps2::iop::kernel {

void state(ps2::state::Stream &s);
void libs_state(ps2::state::Stream &s);
void cdvd_state(ps2::state::Stream &s);
void cdvdfsv_state(ps2::state::Stream &s);

enum Status { kRun = 1, kReady = 2, kWait = 4, kDormant = 16 };
enum WaitKind { kWaitNone, kWaitSleep, kWaitDelay, kWaitSema, kWaitEvent, kWaitVblank = 7, kWaitRpc, kWaitHle };

struct Thread {
    int id{};
    int status{kDormant};
    int priority{};
    int init_priority{};
    std::uint32_t entry{}, stack{}, stack_size{}, gp{}, attr{}, option{};
    int wakeups{};
    WaitKind wait{kWaitNone};
    int wait_id{};
    std::uint64_t order{};
    Cpu context{};
    std::uint32_t rpc_queue{};
    std::uint32_t rpc_server{};
    std::uint32_t event_bits{}, event_mode{}, event_result{};
    bool suspended{};
    std::function<void()> on_exit;

    bool waiting(WaitKind kind, int object = 0) const {
        return status == kWait && wait == kind && wait_id == object;
    }
};

void fault(const char *reason);
std::uint32_t fetch_special(std::uint32_t pc);
void syscall(Cpu &c, std::uint32_t pc);
void set_status(Cpu &c, std::uint32_t value);
extern bool g_switch;
extern bool g_slice_shortened;
extern int g_nesting;
extern bool g_nested_done;
bool preemption_allowed();
// A masked request stays pending, but must not end every instruction
// until the running thread resumes interrupts, blocks or exits.
inline bool switch_pending() {
    return g_nesting ? (g_switch || g_nested_done)
                     : (g_slice_shortened || (g_switch && preemption_allowed()));
}

std::uint64_t now();
std::uint64_t usec_to_cycles(std::uint64_t usec);
// CDVDFSV N command 0x01 transfers sectors into EE memory.
inline std::uint64_t cdvdfsv_read_cycles(std::uint32_t sectors) {
    return usec_to_cycles(400) + std::uint64_t{sectors} * usec_to_cycles(200);
}
void schedule(std::uint64_t at, std::function<void()> action);

enum JobKind : std::uint32_t {
    kJobNone,
    kJobHardTimer,
    kJobAlarm,
    kJobDelayWake = 4,
    kJobSpuTick,
    kJobDmaDone,
    kJobCdRead,
    kJobFsvRead,
    kJobFsvComplete,
    kJobFsvIopRead,
    kJobSifDmaCallback,
    kJobSifReply,
    kJobCount
};
struct Job {
    std::uint32_t kind = kJobNone;
    std::uint32_t a = 0, b = 0, c = 0, d = 0;
};
using JobHandler = void (*)(const Job &);
void register_job(std::uint32_t kind, JobHandler handler);
void schedule(std::uint64_t at, const Job &job);
std::vector<Job> scheduled_movie_reads();

// Shared credit for exact installed reads already scheduled by CDVD.
void stage_disc_read(const Job &job);
void stage_disc_read(const Job &job, disc::NativeRead source);
void discard_disc_read(const Job &job);
std::unique_ptr<std::uint8_t[]> await_disc_read(const Job &job);
std::uint32_t iop_disc_sector_count(const char *what, std::uint32_t dst, std::uint32_t count);
void complete_iop_disc_read(const Job &job);
std::array<std::uint8_t, 8> disc_clock();
void set_disc_error(std::uint32_t error);
std::uint32_t disc_error();

Thread *current();
Thread *thread(int id);
std::size_t thread_count();
void exit_thread(Cpu &c);
int create_thread(std::uint32_t entry, std::uint32_t stack_size, int priority, std::uint32_t gp, std::uint32_t attr, std::uint32_t option);
void start_thread(int id, std::uint32_t a0, std::uint32_t a1 = 0);
bool delete_thread(int id);
void ready(Thread &t);
void block(Cpu &c, WaitKind kind, int id);
void wake(Thread &t, std::uint32_t result);
void reschedule();
bool in_interrupt();
std::uint32_t call_guest(std::uint32_t address, std::uint32_t a0 = 0, std::uint32_t a1 = 0, std::uint32_t a2 = 0, std::uint32_t a3 = 0);

std::uint32_t alloc(std::uint32_t size, int mode = 0, std::uint32_t at = 0);
void free(std::uint32_t address);
std::uint32_t free_total();
std::uint32_t free_max();
std::uint32_t kernel_alloc(std::uint32_t size);
std::uint32_t hle_stub(const HleFunction &function);


void register_library(const std::string &name, std::uint32_t table);
std::uint32_t guest_export(const std::string &name, unsigned ordinal);

struct Module {
    int id;
    std::string name;
    std::uint32_t base, size, entry, gp;
};
const std::map<int, Module> &modules();
std::uint32_t module_buffer_size(std::uint32_t offset);

void register_interrupt(unsigned line, std::uint32_t handler, std::uint32_t arg, std::uint32_t mode);
void release_interrupt(unsigned line);
void enable_interrupt(unsigned line, bool enabled);
void interrupt_state(bool suspended);
bool interrupts_suspended();
void deliver_interrupts();

void install_libraries();
void vblank_edge(bool start);
void install_sif();
void install_cdvdfsv();
void install_cdvd();
void install_io();
void install_io_stubs();  // after every other install_*: see io.cpp

void trace_hle(const char *library, const char *function, const Cpu &c);

inline std::uint32_t arg(const Cpu &c, unsigned index) {
    return index < 4 ? c.r[4 + index] : read32(c.r[29] + 4 * index);
}

extern bool g_trace_hle;
extern bool g_trace_modules;

// Constant exports with the same result share the handler type and dispatch
// code. Each import still carries its own ordinal and trace name.
template<int Result>
inline constexpr auto fixed_result = [](Cpu &c) { c.r[2] = static_cast<std::uint32_t>(Result); };

// Keep one erased call per import. Empty handlers share the two pointers'
// storage and tracing can still be toggled after module registration.
template<class Fn>
struct NamedHandler {
    const char *library, *name;
    [[no_unique_address]] Fn function;

    void operator()(Cpu &c) const {
        if (g_trace_hle) [[unlikely]] trace_hle(library, name, c);
        function(c);
    }
};

template<class Fn>
void def(const char *library, std::uint32_t ordinal, const char *name, Fn function) {
    register_hle(library, ordinal, NamedHandler<Fn>{library, name, std::move(function)});
}

}
