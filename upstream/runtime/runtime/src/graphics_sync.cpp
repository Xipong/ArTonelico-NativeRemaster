#include "graphics_sync.hpp"
#include "ee/hw.hpp"
#include "ps2/state.hpp"

#include <cstdio>
#include <stdexcept>

namespace ps2::graphics_sync {
namespace {
bool intermittent{}, path3_masked{},odd_field{};
std::uint64_t status=0x551B4000ull,interrupt_mask=0x7F00ull;
}

void reset() {
    intermittent=path3_masked=odd_field=false;
    status=0x551B4000ull;interrupt_mask=0x7F00ull;
}
std::uint64_t read_privileged(std::uint32_t address) {
    switch(address&0x1fffu) {
    case 0x1000:return status|(odd_field ? 0x2000u : 0u);
    case 0x1010:return interrupt_mask;
    default:return 0;
    }
}
bool write_privileged(std::uint32_t address,std::uint64_t value) {
    switch(address&0x1ff0u) {
    case 0x1000:
        status&=~(value&0x1fu);
        if(value&0x200u) {status=0x551B4000ull;return true;}
        break;
    case 0x1010:
        interrupt_mask=value;
        if(status&~(interrupt_mask>>8)&0x1fu)hw::intc_raise(0);
        break;
    default:break;
    }
    return false;
}
void vblank() {
    odd_field=!odd_field;status|=8u;
    if(!(interrupt_mask&(8u<<8)))hw::intc_raise(0);
}

std::uint32_t read(std::uint32_t address) {
    // The guest can observe its control settings. There is no graphics FIFO,
    // held packet, active path or synthetic FIFO occupancy to report.
    return (address&0xf0u)==0x20u ? unsigned(intermittent)|(unsigned(path3_masked)<<1) : 0u;
}

void write(std::uint32_t address, std::uint32_t value) {
    if ((address&0xf0u)==0x00u && (value&1u)) reset();
    if ((address&0xf0u)==0x10u) intermittent=(value&1u)!=0;
}

void set_path3_masked(bool masked) { path3_masked=masked; }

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
    stream.pod(intermittent);
    stream.pod(path3_masked);
    stream.pod(status);stream.pod(interrupt_mask);
    stream.pod(odd_field);
}

}
