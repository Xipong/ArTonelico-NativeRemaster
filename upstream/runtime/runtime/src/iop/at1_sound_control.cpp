#include "at1_sound_control.hpp"
#include "ee/kernel.hpp"
#include "iop/iop_hw.hpp"
#include "iop/iop.hpp"
#include "iop/kernel.hpp"
#include "iop/sif.hpp"
#include "iop/at1_spu_mixer.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"

#include <stdexcept>

namespace ps2::at1_sound_control {

namespace {

bool voice_transfer_ready(unsigned core) {
    // The movie decoder still uses libsd's voice transfers. Its nonblocking
    // status is authoritative after the sound DMA interrupt has run.
    constexpr unsigned voice_transfer_status = 19;
    const auto entry = iop::kernel::guest_export("libsd", voice_transfer_status);
    if (!entry) throw std::runtime_error("Missing movie sound device");
    return iop::kernel::call_guest(entry, core, 0) == 1;
}

bool reverb_work_available() {
    constexpr unsigned primary_sound_dma_control = 0x1f8010c8;
    if (iop::spu2::voice_transfer_active(0) ||
        (iop::hw::read(primary_sound_dma_control, 4) & 0x01000000u))
        return false;

    // ClearEffectWorkArea also requires an acknowledged transfer. Polling
    // VoiceTransStatus here would consume a pending libsd completion instead.
    constexpr unsigned clear_effect_work_area = 25;
    const auto entry = iop::kernel::guest_export("libsd", clear_effect_work_area);
    if (!entry) throw std::runtime_error("Missing movie sound device");
    const auto high = iop::read32(entry + 0x64);
    const auto low = iop::read32(entry + 0x6c);
    if ((high >> 16) != 0x3c03u || (low >> 16) != 0x8c63u)
        throw std::runtime_error("Unexpected libsd sound transfer status");
    const auto acknowledged = (high << 16) + static_cast<std::int16_t>(low);
    return iop::read32(acknowledged) == 1;
}

}

bool omit_sound_module(Cpu &c) {
    const auto slot = c.r[4].w[0];
    if (slot < 6 || slot > 11) return false;
    st32(0xa7d440 + 4 * slot, -1u);
    st32(0xa7d478 + 4 * slot, 0u);
    set32(c.r[2], 0);
    c.pc = c.r[31].w[0];
    return true;
}

void initialize_sound(Cpu &c) {
    if (!sif::guest_server_ready(0x90000200u)) {
        // CRI registers its guest endpoint after ColdInit and its SPU setup.
        // The module-load reply alone does not establish that order.
        c.pc = 0x143800;
        kernel::wait_for_game_audio(c, kernel::GameAudioEvent::cinematic_device_ready);
        return;
    }
    iop::spu2::configure_game_mixer(reverb_work_available());
    c.pc = c.r[31].w[0];
}

void clear_reverb_work(Cpu &c) {
    // The retail clear refuses to reuse transfer channel 0 while it is busy.
    // The game has already settled both channels at stage teardown.
    if (reverb_work_available()) iop::spu2::clear_game_reverb_work();
    c.pc = c.r[31].w[0];
}

void await_voice_transfers(Cpu &c) {
    if (!voice_transfer_ready(0) || !voice_transfer_ready(1)) {
        c.pc = 0x143a1c;
        kernel::wait_for_game_audio(c, kernel::GameAudioEvent::voice_transfer_complete);
        return;
    }
    c.pc = c.r[31].w[0];
}

void begin_movie() { iop::spu2::begin_cinematic_audio(); }
void end_movie() { iop::spu2::end_cinematic_audio(reverb_work_available()); }

}
