#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace ps2 {

// An immutable projection of a logical device write. Reading it may wait
// for storage, but never reads or mutates EE RAM or the writer's metadata.
struct DeviceRamBytes {
    virtual ~DeviceRamBytes() = default;
    virtual bool readable() const = 0;
    virtual void copy(std::size_t extent, std::size_t offset, std::span<std::uint8_t> out) const = 0;
};

class OwnedRamSnapshot {
    struct Part {
        std::shared_ptr<const DeviceRamBytes> source;
        std::size_t extent, offset, destination, bytes;
    };
    std::vector<Part> parts_;
    std::vector<std::uint8_t> bytes_;
    friend std::optional<OwnedRamSnapshot> snapshot_deferred_ram_region(std::uint32_t, std::size_t);
public:
    OwnedRamSnapshot() = default;
    OwnedRamSnapshot(OwnedRamSnapshot &&) = default;
    OwnedRamSnapshot &operator=(OwnedRamSnapshot &&) = default;

    std::size_t retained_bytes() const {
        return bytes_.capacity() + parts_.capacity() * sizeof(Part);
    }

    bool ready() const {
        return std::all_of(parts_.begin(), parts_.end(), [](const Part &p) { return p.source->readable(); });
    }

    std::span<const std::uint8_t> resolve() & {
        for (const auto &p : parts_)
            p.source->copy(p.extent, p.offset, std::span(bytes_).subspan(p.destination, p.bytes));
        parts_.clear();
        return bytes_;
    }
};

}
