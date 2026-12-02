#pragma once

#include "at1_texture_manager.hpp"
#include "at1_display_source.hpp"
#include "at1_surface_source.hpp"
#include <array>
#include <stdexcept>
#include <vector>

namespace native_image_fixture {

inline void publish(const ps2::at1_tim2_transfer::Upload &value) {
    using namespace ps2;
    const auto previous=at1_tim2_transfer::submit.exchange(
        +[](Cpu&,unsigned,const at1_tim2_transfer::Upload&){return true;});
    Cpu cpu{};
    const auto accepted=at1_tim2_transfer::publish(cpu,0,value);
    at1_tim2_transfer::submit.store(previous);
    if(!accepted)throw std::runtime_error("source fixture publication failed");
}

inline void publish(unsigned descriptor,unsigned part,unsigned bank=0) {
    constexpr std::array<std::uint8_t,64> pixels{};
    publish({{descriptor,part,bank},4,4,0,pixels});
}

// Give the native execution the same initially available source images as
// its retail oracle. The production path must then tolerate deliberately
// contradictory values in the former placement slots.
inline void seed(unsigned descriptor) {
    using namespace ps2;
    if(!source_memory_revision::ram_generation)source_memory_revision::replace_ram(PS2_RAM);
    at1_tim2_transfer::invalidate(descriptor);
    const auto image=ld32(descriptor),palette=ld32(descriptor+4);
    if(std::int32_t(image)>=0)publish(descriptor,0);
    if(std::int32_t(palette)>=0)publish(descriptor,1,ld16(descriptor+306));
    st32(descriptor,image^0x80000000u);
    st32(descriptor+4,palette^0x80000000u);
}

inline void complete(unsigned target,unsigned descriptor) {
    using namespace ps2;
    if(target==0x10cbd4)publish(descriptor,0);
    if(target==0x10cd80)publish(descriptor,1,ld16(descriptor+304));
}

template<class Call> std::vector<Call> source_calls(std::vector<Call> calls) {
    std::erase_if(calls,[](const auto &call){return call.pc==0x10d954;});
    return calls;
}

struct Surface {
    std::uint64_t id{};
    std::shared_ptr<const void> lease;
};
inline Surface surface(unsigned index,unsigned object,unsigned width,unsigned height) {
    using namespace ps2;
    const auto descriptor=at1_texture_manager::descriptors+index*320;
    std::memset(PS2_RAM+descriptor,0xff,320);
    st64(descriptor+32,(std::uint64_t(std::countr_zero(width))<<26) |
                       (std::uint64_t(std::countr_zero(height))<<30) | (1ull<<34));
    using namespace at1::display_resources;
    const SurfaceSpec spec{width,height,ColorFormat::rgba8,DepthFormat::unsigned16};
    if(index==4) {
        const auto lease=at1::surface_resources::create(object,scene_source::world_epoch.load(),spec);
        at1_surface_source::select_texture(lease);return {lease->color.value,lease};
    }
    const auto lease=at1_display_source::owner.initialize(object,scene_source::world_epoch.load(),spec,{width,height});
    at1_display_source::owner.bind_texture_color(index-2,index-2);
    return {lease->colors[index-2].value,lease};
}
inline void retire_surface(unsigned object) {
    ps2::at1_surface_source::clear();at1::surface_resources::retire(object);
    ps2::at1_display_source::owner.reset();
}

} // namespace native_image_fixture
