#pragma once

#include "ps2/system.hpp"
#include "ps2/disc.hpp"
#include "iop/sif.hpp"
#define AT1_FIXTURE_ABORT_MMIO
#include "ee_ram_only.hpp"

// Dispatch, kernel and hardware registers execute their production code.
// These fixtures admit no peripheral DMA or rendered surface operations.
namespace ps2 {
// These CPU fixtures use physical RAM only.
std::uint32_t physical(std::uint32_t a) { if (a >= kRamSize) std::abort(); return a; }
#ifndef AT1_STATE_FIXTURE_WITH_DISC
// An unarmed restart must never reach the disc in an unmounted machine.
namespace disc {
std::uint64_t mount_revision() { std::abort(); }
std::optional<Entry> find(const std::string &) { std::abort(); }
}
#endif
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
int dma_stat(std::uint32_t) { std::abort(); }
std::uint32_t set_dma(std::uint32_t, std::uint32_t) { std::abort(); }
void packet_processed() { std::abort(); }
std::uint32_t get_reg(std::uint32_t) { std::abort(); }
void set_reg(std::uint32_t, std::uint32_t) { std::abort(); }
}
}
