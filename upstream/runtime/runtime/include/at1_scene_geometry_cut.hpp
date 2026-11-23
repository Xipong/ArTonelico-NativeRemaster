#pragma once

#include "at1_scene_geometry.hpp"
#include "at1/wgpu_scene_fan.hpp"
#include <utility>

namespace ps2::at1_scene_geometry {
namespace scene_fan = ::at1::wgpu_scene::fan;

// The original TEX0/state prefix has already run. The append operation
// commits a load/store pass on the observed pair in normal command order,
// or leaves it untouched. Only then is the suffix delivered without kicks.
// Neither a pending queue ticket nor a recording on an auxiliary target is
// sufficient. A failure delivers the original suffix exactly once.
template<class Append,class Deliver>
bool replace_closed_fan(const Work &work, const Position &expected, const Position &current,
                        std::span<const std::uint8_t> bytes, const scene_fan::Pair &live,
                        std::uint64_t order, const scene_fan::Closure &proof,
                        Append &&append, Deliver &&deliver) {
    return replace_at(work,expected,current,bytes,[&](const Target &,const author::Group &group) {
        return work.source.writer==Writer::clipped_fan &&
            current.target.stamp.layout==live.layout && current.target.writes==proof.writes &&
            scene_fan::can_publish(group,work.depth_max,live,order,proof) && append(group);
    },std::forward<Deliver>(deliver));
}

using DeliverFan = void (*)(void *,std::span<const std::uint8_t>,std::optional<std::uint64_t>);
} // namespace ps2::at1_scene_geometry

namespace ps2::gs::gpu::hw {
at1_scene_geometry::scene_fan::Pair scene_clipped_fan_pair() noexcept;
// Call at the actual GIF fan boundary, after flushing the old prefix, with
// the closed reader list preflighted by the same owner that controls seal
// and transfers. No legacy read can be satisfied by this native-only cut.
bool replace_scene_clipped_fan(const at1_scene_geometry::Work &,const at1_scene_geometry::Position &expected,
                               const at1_scene_geometry::Position &current,std::span<const std::uint8_t> bytes,
                               const at1_scene_geometry::scene_fan::Closure &,void *context,
                               at1_scene_geometry::DeliverFan deliver);
} // namespace ps2::gs::gpu::hw
