#pragma once

#include "ps2/ram_address.hpp"
#include <compare>

namespace ps2::at1_tim2_transfer {
inline constexpr std::uint64_t kNativeSourceBit=std::uint64_t{1}<<63;
}

namespace ps2::scene_source {

// One object/part/bank addresses the transfer, queued draw and publication.
// The registry assigns a fresh revision when the bytes at this address change.
struct ImageSource {
    std::uint64_t object{};
    std::uint32_t part{},bank{};
    auto operator<=>(const ImageSource &) const =default;
    bool native() const { return (object&at1_tim2_transfer::kNativeSourceBit)!=0; }
    bool valid() const {
        if (!object) return !part && !bank;
        const bool owner=native() ? (object&~at1_tim2_transfer::kNativeSourceBit)!=0 :
            !(object&15u) && object<=ram_address::kSize-320u;
        return owner && part<=1u && bank<=0xffffu && (part || !bank);
    }
    explicit operator bool() const { return object!=0; }
};

// A material selects both an uploaded palette asset and its source layout.
// Values are captured by its author before queueing; retained draws never
// consult a mutable CLUT slot or the source descriptor again.
struct PaletteSource {
    enum class Order : std::uint32_t { linear,index4,index8 };
    ImageSource image{};
    std::uint32_t first{},count{},row{},column{};
    Order order{Order::linear};
    bool operator==(const PaletteSource &) const = default;
    explicit operator bool() const { return bool(image); }
};

} // namespace ps2::scene_source
