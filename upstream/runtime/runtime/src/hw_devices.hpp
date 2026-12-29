#pragma once

namespace ps2::hw::devices {
// Device slots between the last IOP event and the first kernel alarm.
inline constexpr int graphics_event_slots = 0;
// Which pending hardware state is explicit in the checkpoint layout.
inline constexpr bool saves_dma_waits = true;
inline constexpr bool saves_intc_latch = false;
}
