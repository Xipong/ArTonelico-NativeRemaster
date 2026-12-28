#include "dmac.hpp"
#include "ee/hw.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include "vu_micro.hpp"
#include "graphics_sync.hpp"

#include <cstring>
#include <stdexcept>

namespace ps2::dmac::bus {

// The remaining VU0 microcode and data have ordinary DMA-visible storage.
// All graphics source data belongs to the native scene, never a VU1 mirror.
std::uint8_t *vu_window(std::uint32_t address, bool write) {
    if ((address & 0x7FFF0000u) != 0x11000000u) return nullptr;
    const std::uint32_t area = (address >> 12) & 0xFu;
    if (area >= 0x8u) throw std::runtime_error("Native scene received a retired VU1 DMA access");
    switch (area) {
    case 0x0: if (write) vu::code_changed(); return g_vu0_code + (address & 0xFF0u);
    case 0x4: return g_vu0_mem + (address & 0xFF0u);
    default: return nullptr;
    }
}

const std::uint8_t *source(std::uint32_t address,std::size_t bytes=16) {
    if (address & 0x80000000u) return g_spr+(address & (kScratchpadSize - 1));
    if (const std::uint8_t *vu = vu_window(address, false)) [[unlikely]] return vu;
    return ram_access_range(address & (kRamSize - 16),bytes);
}

void write_qword(std::uint32_t address, const std::uint8_t *bytes, const char *) {
    if (address & 0x80000000u) {
        std::memcpy(g_spr + (address & (kScratchpadSize - 1)), bytes, 16);
    } else if (auto *vu = vu_window(address, true)) [[unlikely]] {
        std::memcpy(vu, bytes, 16);
    } else {
        copy_to_ram(address & (kRamSize - 16), bytes, 16);
    }
}

bool group_spr_writes(std::uint32_t at, std::uint32_t bytes) {
    // Preserve each observation and revision, including deferred device
    // ranges whose overwrite can split a pending projection.
    if (!bytes || deferred_ram::pending.load(std::memory_order_relaxed)) return false;
    constexpr auto shift = ram_write_pages::shift;
    const auto last = (at + bytes - 1) >> shift;
    for (auto page = at >> shift; page <= last; ++page)
        if (ram_write_pages::load(page)) return false;
    return true;
}

bool group_ipu_writes() { return true; }

void write_ram(std::uint32_t at, const std::uint8_t *bytes, std::size_t n, const char *) {
    copy_to_ram(at, bytes, n);
}

template<class Payload>
void send_gif(std::uint32_t qwc, Payload) {
    graphics_sync::retired_transfer(graphics_sync::Port::dma, qwc);
}

void read_image(std::uint32_t, std::uint32_t) {
    throw std::logic_error("unowned graphics FIFO read reached native runtime");
}

void complete(unsigned ch) { hw::dmac_raise(ch); }

} // namespace ps2::dmac::bus

#include "dmac_controller.inl"

namespace ps2::dmac {

void state(ps2::state::Stream &s) {
    s.tag("dmac");
    s.pod(g_ch);
    s.fields(g_ctrl, g_pcr, g_sqwc, g_rbsr, g_rbor, g_stadr, g_enable);
    s.fields(g_start_pending, g_mfifo_waiting);
}

}

