// Production dispatch now runs the registered callback that wakes the worker.
#include "../fixtures/ee_device_boundaries.hpp"
#include "dmac.hpp"
#include "ipu/ipu.hpp"
#include "vif.hpp"

// hw::read32 handles D_STAT directly, before routing peripheral reads.
// Reaching a peripheral is a test failure, even for an ownership query.
namespace ps2::dmac {
bool owns(std::uint32_t) { std::abort(); }
std::uint32_t read(std::uint32_t) { std::abort(); }
}
namespace ps2::vif { std::uint32_t read(int, std::uint32_t) { std::abort(); } }
namespace ps2::ipu { std::uint32_t read32(std::uint32_t) { std::abort(); } }

namespace ps2::vu { void code_changed() {} }
