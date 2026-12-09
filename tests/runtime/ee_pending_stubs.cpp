// Fixture boundaries only. EE kernel, INTC/DMAC registers, context save/restore,
// interrupt-enable entrypoints, and syscall dispatcher are production sources.
// The upstream handlers use kHandlerReturn; no guest instruction is fabricated.
#include "../fixtures/ee_device_boundaries.hpp"

namespace ps2 {
void dispatch(Cpu&, std::uint32_t, std::uint32_t) { std::abort(); }
void invalidate_window_instances() { std::abort(); }
bool has_code(std::uint32_t) { return false; }
namespace vu { void code_changed() {} }
}
