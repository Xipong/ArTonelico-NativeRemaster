#pragma once

#include "iop/cpu_memory.hpp"

namespace ps2::iop {

using HleFunction = void (*)(Cpu &);
namespace kernel {
using Import = std::pair<std::string, std::uint32_t>;
struct Binding {
    std::uint32_t id;
    const char *name;
    HleFunction target;
};
// An ordinary guest call only needs invoke. A null slot selects the
// diagnostic path for a missing import or a traced function.
struct Handler {
    HleFunction invoke;
    const std::pair<const Import, Binding> *binding;
};
extern std::vector<Handler> g_hle;
extern bool g_trace_hle;
void report_hle(Cpu &c, std::uint32_t id);
}
inline void call_hle(Cpu &c, std::uint32_t id) {
    if (id >= kernel::g_hle.size() || !kernel::g_hle[id].invoke) [[unlikely]]
        return kernel::report_hle(c, id);
    kernel::g_hle[id].invoke(c);
}

void reset();
// The IOP starts again with only its own (native) modules, as after SIF command 0x80000003 with no image: every module, thread,
// semaphore, timer, interrupt handler, file and RPC server of the game is gone and the SIF state is new. The clock goes on.
void soft_reset();
void run(std::uint64_t ee_cycles);
std::uint64_t cycles();
void raise_interrupt(unsigned line);
void vblank(bool start);
bool idle();
void dump();

std::int32_t load_module(const std::string &path, const std::string &args, std::function<void(int, int)> done = {});
std::int32_t load_module_buffer(const std::vector<std::uint8_t> &data, const std::string &path, const std::string &args,
                                std::function<void(int, int)> done = {});
void set_trace(bool modules, bool hle);

}
