#pragma once

#include "ps2/ram_address.hpp"
#include <atomic>
#include <cstdint>

namespace ps2::scene_source {

// Source memory already has a single write-notification boundary. Native
// resources subscribe there so unchanged geometry is neither decoded nor
// copied on a camera update. This callback belongs to the emulation owner.
using WorldWriteObserver=void (*)(std::uint32_t,unsigned);
inline std::atomic<WorldWriteObserver> world_write_observer{};
inline std::atomic<std::uint64_t> world_epoch{1};
inline constexpr unsigned world_ram_bytes=ram_address::kSize;
inline constexpr unsigned world_page_shift=12,world_page_count=world_ram_bytes>>world_page_shift;

} // namespace ps2::scene_source
