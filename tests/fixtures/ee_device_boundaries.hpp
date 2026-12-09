#pragma once

#include "ps2/system.hpp"
#include "iop/sif.hpp"
#define AT1_FIXTURE_ABORT_MMIO
#include "ee_ram_only.hpp"

// Dispatch, kernel and hardware registers execute their production code.
// These fixtures admit no peripheral DMA or rendered surface operations.
namespace ps2 {
namespace renderer {
void reset() {}
void reset_source_surfaces() { std::abort(); }
}
namespace iop { void run(std::uint64_t) {} }
namespace at1_event_vm { void discard_thread(int) {} }
namespace vif { void reset() {} }
namespace vu { void reset() {} }
namespace dmac { void reset() {} }
namespace ipu { void reset() {} }
namespace sif {
void pump() {}
std::int32_t dma_stat(std::uint32_t) { std::abort(); }
std::uint32_t set_dma(std::uint32_t, std::uint32_t) { std::abort(); }
void packet_processed() { std::abort(); }
std::uint32_t get_reg(std::uint32_t) { std::abort(); }
void set_reg(std::uint32_t, std::uint32_t) { std::abort(); }
}
}
