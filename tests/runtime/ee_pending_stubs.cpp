// Production dispatch now runs the registered callback that wakes the worker.
#include "../fixtures/ee_device_boundaries.hpp"
#include "dmac.hpp"
#include "ipu/ipu.hpp"
#include "vif.hpp"

// hw::read32 and hw::write32 handle D_STAT and INTC_STAT before routing peripheral I/O.
// Reaching a peripheral is a test failure, even for an ownership query.
namespace ps2::dmac {
bool owns(std::uint32_t) { std::abort(); }
std::uint32_t read(std::uint32_t) { std::abort(); }
void write(std::uint32_t, std::uint32_t) { std::abort(); }
void enable_write(std::uint32_t) { std::abort(); }
}
namespace ps2::vif {
std::uint32_t read(int, std::uint32_t) { std::abort(); }
void write(int, std::uint32_t, std::uint32_t) { std::abort(); }
}
namespace ps2::ipu {
std::uint32_t read32(std::uint32_t) { std::abort(); }
void write32(std::uint32_t, std::uint32_t) { std::abort(); }
}

namespace ps2::vu { void code_changed() {} }
