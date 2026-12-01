// Fixture boundaries only. EE kernel, INTC/DMAC registers, context save/restore,
// interrupt-enable entrypoints, and syscall dispatcher are production sources.
// The upstream handlers use kHandlerReturn; no guest instruction is fabricated.
#include "ps2/system.hpp"
#include "ps2/memory.hpp"
#include "iop/sif.hpp"
#include <cstdlib>
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{};
alignas(64) std::uint8_t g_spr[16384]{};
bool g_watch_on = false;
std::uint32_t g_watch_base = 0, g_watch_end = 0;
void watch_hit(std::uint32_t, unsigned, const char*) { std::abort(); }
std::uint8_t slow_ld8(std::uint32_t) { std::abort(); }
std::uint32_t slow_ld32(std::uint32_t) { std::abort(); }
void slow_st8(std::uint32_t, std::uint8_t) { std::abort(); }
void slow_st32(std::uint32_t, std::uint32_t) { std::abort(); }
void dispatch(Cpu&, std::uint32_t, std::uint32_t) { std::abort(); }
void invalidate_window_instances() { std::abort(); }
bool has_code(std::uint32_t) { return false; }
namespace renderer {
void reset() {}
std::uint64_t read_privileged(std::uint32_t) { std::abort(); }
void write_privileged(std::uint32_t, std::uint64_t) { std::abort(); }
}
namespace graphics_sync { void reset() {} }
namespace vif { void reset() {} }
namespace vu { void reset() {} }
namespace dmac { void reset() {} }
namespace ipu { void reset() {} }
namespace sif {
std::int32_t dma_stat(std::uint32_t) { std::abort(); }
std::uint32_t set_dma(std::uint32_t, std::uint32_t) { std::abort(); }
void packet_processed() { std::abort(); }
std::uint32_t get_reg(std::uint32_t) { std::abort(); }
void set_reg(std::uint32_t, std::uint32_t) { std::abort(); }
}
}
