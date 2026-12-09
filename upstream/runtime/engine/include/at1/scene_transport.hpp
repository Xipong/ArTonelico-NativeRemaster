#pragma once

#include <cstdint>

namespace at1::scene_transport {

// The author snapshots both IDs when it starts collecting work. The render
// owner supplies its current IDs at delivery; neither ID is a guest address
// or a frame counter that can rewind at load. Zero means no admitted target.
struct Stamp {
    std::uint64_t scene{}, layout{};
    explicit operator bool() const noexcept { return scene != 0 && layout != 0; }
    bool operator==(const Stamp &) const = default;
};

enum class Delivery { delivered, stale, unknown_ticket, partial, waiting };

} // namespace at1::scene_transport
