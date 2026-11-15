#pragma once
#include <cstdint>

namespace ps2 {
// EE owner after vblank increment, immediately before kPresent post. Seals the
// immutable draw interval, then opens the next collection interval.
void native_pointer_submitted(std::uint64_t frame);
// Presentation owner -> EE modal coordinator mailbox. Exact queued frame;
// false also retires a failed/skipped surface presentation. Never reads RAM.
void native_pointer_presented(std::uint64_t frame, bool success);
}
