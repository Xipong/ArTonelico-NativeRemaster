#pragma once
#include "iop/kernel.hpp"
#include "ee/kernel.hpp"

namespace ps2::iop::kernel_profile {
using namespace kernel;

// The checkpoint stores both heaps in place and USB words in the MMIO map.
// Ordinal 3 is reserved. A cancelled alarm retains its deadline as kJobNone.
inline constexpr JobKind job_ids[] = {
    kJobNone, kJobHardTimer, kJobAlarm, kJobCount, kJobDelayWake, kJobSpuTick, kJobDmaDone,
    kJobCdRead, kJobFsvRead, kJobFsvIopRead, kJobSifDmaCallback, kJobSifBindRetry
};
inline constexpr bool chronological_jobs = false;
inline constexpr bool mailbox_destination = false;
inline constexpr bool separate_usb_bank = false;

inline void voice_transfer_complete() {
    ps2::kernel::wake_game_audio(ps2::kernel::GameAudioEvent::voice_transfer_complete);
}

} // namespace ps2::iop::kernel_profile
