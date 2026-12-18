#pragma once

#include "native_memory.hpp"

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace ps2::state {
class Stream;
}

namespace ps2::iop {

void state(ps2::state::Stream &s);

inline constexpr std::uint32_t kRamSize = 2u << 20;
inline constexpr std::uint32_t kClockDivider = 8;
inline constexpr std::uint32_t kHleOpcode = 0x3Fu;

extern std::uint8_t g_ram[];

struct Cpu {
    std::uint32_t r[32];
    std::uint32_t hi, lo;
    std::uint32_t pc, npc;
    std::uint32_t status, cause, epc;
};

extern Cpu g_cpu;

inline std::uint32_t phys(std::uint32_t a) { return a & 0x1FFFFFFFu; }

inline std::uint32_t ram_offset(std::uint32_t a) { return phys(a) & (kRamSize - 1); }
inline std::uint8_t *ram_ptr(std::uint32_t a) { return g_ram + ram_offset(a); }
inline bool ram_fits(std::uint32_t a, std::uint64_t n) { return n <= kRamSize - ram_offset(a); }

void bad_span(const char *what, std::uint32_t address, std::uint64_t size, const char *outcome);
void put_ram(const char *what, std::uint32_t dst, const void *data, std::size_t n);

// For already admitted mirrored RAM only. A copy crossing several mirrors
// runs in address order so the final pass owns any overlapping destination.
inline void ram_chunks(std::uint32_t address, std::size_t bytes, auto visit) {
    auto offset = ram_offset(address);
    while (bytes) {
        const auto size = std::min<std::size_t>(bytes, kRamSize - offset);
        visit(g_ram + offset, size);
        bytes -= size;
        offset = 0;
    }
}

inline void copy_to_iop_ram(std::uint32_t dst, const std::uint8_t *data, std::size_t bytes) {
    ram_chunks(dst, bytes, [&](std::uint8_t *out, std::size_t size) {
        std::memcpy(out, data, size);
        data += size;
    });
}

inline std::uint32_t ram32(std::uint32_t a) {
    std::uint32_t v;
    std::memcpy(&v, ram_ptr(a), 4);
    return v;
}

inline void set_ram32(std::uint32_t a, std::uint32_t v) { std::memcpy(ram_ptr(a), &v, 4); }

inline std::size_t ram_string_length(std::uint32_t a, std::size_t limit) {
    return native_memory::find({g_ram, kRamSize}, ram_offset(a), limit, 0);
}

inline std::string ram_bytes(std::uint32_t a, std::size_t length) {
    if (ram_fits(a, length)) return {reinterpret_cast<const char *>(ram_ptr(a)), length};
    std::string result;
    result.reserve(length);
    ram_chunks(a, length, [&](const std::uint8_t *src, std::size_t size) {
        result.append(reinterpret_cast<const char *>(src), size);
    });
    return result;
}

inline std::string ram_string(std::uint32_t a, std::size_t limit = 256) {
    return ram_bytes(a, ram_string_length(a, limit));
}

std::uint8_t read8(std::uint32_t a);
std::uint16_t read16(std::uint32_t a);
std::uint32_t read32(std::uint32_t a);
void write8(std::uint32_t a, std::uint8_t v);
void write16(std::uint32_t a, std::uint16_t v);
void write32(std::uint32_t a, std::uint32_t v);
// PS2_WATCH_IOP (hw.cpp): the library functions that write memory on the IOP's behalf say so here
// PS2_WATCH_IOP's range (0 and 0 when off); the interpreter's inline stores go the slow way while it is set
extern std::uint32_t g_watch_lo, g_watch_hi;
void watch_copy(const char *what, std::uint32_t dst, std::uint32_t src, std::uint32_t bytes, std::uint32_t caller);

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
