#pragma once
#include <cstdint>
#include "native_input_geometry.hpp"

namespace at1::dialogue_scene { struct Receipt; }
namespace ps2 {
// native queue aspect: 0 inherits the ordinary 4:3 mode, 1 forces 4:3, 2 forces 16:9.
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
// Intentional playout reserves storage; only a display ACK admits input.
void native_pointer_submitted(std::uint64_t frame,bool viewport_matches,unsigned playout_ticks);
// Host-only provenance rides along the retained picture and async completion.
// Guest frames are already bounded to 32 bits by the native queue. Zero is an
// untracked redraw; never map it to a pending source after a timeline change.
inline constexpr std::uint64_t native_pointer_source(std::uint32_t timeline, std::uint32_t frame) noexcept {
    return frame ? (std::uint64_t(timeline)<<32) | frame : 0;
}
inline constexpr std::uint32_t native_pointer_source_frame(std::uint64_t source) noexcept {
    return static_cast<std::uint32_t>(source);
}
inline constexpr std::uint32_t native_pointer_source_timeline(std::uint64_t source) noexcept {
    return static_cast<std::uint32_t>(source>>32);
}

// Presentation owner -> EE modal coordinator mailbox. Exact queued source;
// false also retires a failed/skipped surface presentation. Never reads RAM.
void native_pointer_presented(std::uint64_t source, bool success);
// The actual render route may fall back to the original 4:3 raster even when
// the source requested a native wide scene. Keep surface success independent:
// keyboard owners and separately presented native window pages still work.
void native_pointer_presented(std::uint64_t source, bool success, bool source_viewport_matches);
void native_pointer_presented(std::uint64_t source,bool success,bool source_viewport_matches,
                              const ::at1::dialogue_scene::Receipt &side);
void native_pointer_presented(std::uint64_t source,bool success,bool source_viewport_matches,
                              const ::at1::dialogue_scene::Receipt &side,desktop_input::GeometryReceipt geometry);
}
