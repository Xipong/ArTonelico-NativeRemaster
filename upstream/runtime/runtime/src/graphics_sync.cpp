#include "graphics_sync.hpp"
#include "ee/graphics_registers.hpp"
#include "ps2/state.hpp"

#include <cstdio>
#include <stdexcept>

namespace ps2::graphics_sync {
namespace {
gs::GifControl gif;
gs::Registers registers;
}

void reset() {
    gif = {};
    registers = {};
}
std::uint64_t read_privileged(std::uint32_t address) { return registers.read(address); }
bool write_privileged(std::uint32_t address, std::uint64_t value) { return registers.write(address, value); }
void vblank() { registers.vblank(); }

std::uint32_t read(std::uint32_t address) { return gif.read(address); }
void write(std::uint32_t address, std::uint32_t value) { gif.write(address, value); }
void set_path3_masked(bool masked) { gif.path3_masked = masked; }

void retired_transfer(Port port, std::uint32_t qwc) {
    if (!qwc) return;
    const char *origin="unknown";
    switch (port) {
    case Port::dma: origin="DMA2"; break;
    case Port::vif_direct: origin="VIF DIRECT"; break;
    case Port::fifo: origin="EE graphics FIFO"; break;
    }
    char message[160];
    std::snprintf(message,sizeof message,
        "Unmigrated graphics source reached retired %s transport (%u quadwords)",origin,qwc);
    throw std::runtime_error(message);
}

void state(state::Stream &stream) {
    stream.tag("gfxsync");
    stream.pod(gif.intermittent);
    stream.pod(gif.path3_masked);
    stream.pod(registers.status);
    stream.pod(registers.interrupt_mask);
    stream.pod(registers.odd_field);
}

}
