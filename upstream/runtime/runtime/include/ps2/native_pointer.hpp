#pragma once
#include <cstdint>

namespace ps2 {
// GS queue aspect: 0 inherits the ordinary 4:3 mode, 1 forces 4:3, 2 forces 16:9.
// Unknown/missing wide stamps must not bless host-normalized pointer geometry.
inline constexpr bool native_pointer_viewport_matches(bool requested_wide,
        bool wide_enabled, std::uint32_t queued_aspect) noexcept {
    if (!wide_enabled) return !requested_wide && queued_aspect == 0;
    return queued_aspect == (requested_wide ? 2u : 1u);
}

// EE owner after vblank increment, immediately before kPresent post. Seals the
// immutable draw interval, then opens the next collection interval.
// viewport_matches compares the queued render aspect with host normalization.
// False still seals source keyboard ownership, but cannot authenticate pointer geometry.
void native_pointer_submitted(std::uint64_t frame, bool viewport_matches);
// Presentation owner -> EE modal coordinator mailbox. Exact queued frame;
// false also retires a failed/skipped surface presentation. Never reads RAM.
void native_pointer_presented(std::uint64_t frame, bool success);
// The actual render route may fall back to the original 4:3 raster even when
// the source requested a native wide scene. Keep surface success independent:
// keyboard owners and separately presented native window pages still work.
void native_pointer_presented(std::uint64_t frame, bool success, bool source_viewport_matches);
}
