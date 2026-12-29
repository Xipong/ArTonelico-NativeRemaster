#pragma once

#include "ps2/image_source.hpp"
#include "ps2/ram_address.hpp"

namespace ps2::at1_tim2_transfer {
inline constexpr auto kNativeSourceBit=scene_source::ImageSource::native_bit;
}

namespace ps2::scene_source {

// Only the transfer adapter knows the guest descriptor size and the range of
// banks published by the game. The renderer treats the key as opaque.
inline bool valid_image_source(ImageSource source) {
    if (!source.object) return !source.part && !source.bank;
    const bool owner=source.native() ? (source.object&~ImageSource::native_bit)!=0 :
        !(source.object&15u) && source.object<=ram_address::kSize-320u;
    return owner && source.part<=1u && source.bank<=0xffffu && (source.part || !source.bank);
}

} // namespace ps2::scene_source
