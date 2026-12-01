#pragma once

#include <cstdint>

namespace ps2::state { class Stream; }

namespace ps2::graphics_sync {

// EE-visible control only. Native scenes and images have their own ordered
// owners; this boundary has no graphics command parser, queue or draw state.
void state(state::Stream &stream);
void reset();
std::uint32_t read(std::uint32_t address);
void write(std::uint32_t address, std::uint32_t value);
void set_path3_masked(bool masked);
std::uint64_t read_privileged(std::uint32_t address);
// Returns a source-surface reset request, independent of interrupt state.
bool write_privileged(std::uint32_t address,std::uint64_t value);
void vblank();

enum class Port { dma, vif_direct, fifo };
// An unexpected retail graphics producer must be migrated at its source.
// Deliberately accept no data pointer: raw commands cannot enter a renderer.
void retired_transfer(Port port, std::uint32_t qwc);

}
