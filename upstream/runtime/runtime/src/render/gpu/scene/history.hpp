#pragma once

#include "world_material.hpp"
#include <limits>

namespace ps2::renderer::gpu::hw {
namespace live {

namespace local {

// Capture uses only frozen material/geometry. Gather assigns separate scratch
// ranges and can share one wave across intervening destination writers.
// Interlock needs no sample arena and groups only contiguous commands, so its
// depth publication completes before the next consumer.
std::vector<HeldFieldWave> plan_held_fields(std::span<const OwnedScene::Action> actions,
        std::span<const HeldFieldWave::Box> sampled,std::span<const std::uint8_t> admitted,
        bool transient,bool ordered,std::size_t split=std::numeric_limits<std::size_t>::max());
}

// Initializing a retained destination is always work in the caller's
// encoder, never an implicit queue write from mapped GPU memory.
OwnedScene::Buffer upload_scene_range(At1VkDevice device,std::span<const std::byte> data,At1VkBufferUsage usage);

inline constexpr std::int64_t visual_history_ns=2*visual_state::tick_ns;

// CT24 Screen sprites read and write only the RGB at their covered sample.
// An opaque layer hides every earlier sprite inside both its unrounded quad
// and its physical scissor. Keep the comparisons in those same two spaces:
// conservative pixel bounds have a guard band and cannot certify coverage.
struct ScreenSpriteRect {
    float left,top,right,bottom;
    const std::uint32_t *scissor;

    bool covers(const ScreenSpriteRect &other) const {
        if (left>other.left || top>other.top || right<other.right || bottom<other.bottom) return false;
        for (unsigned axis=0;axis<2;++axis) {
            if (scissor[axis]>other.scissor[axis] ||
                scissor[axis]+scissor[axis+2]<other.scissor[axis]+other.scissor[axis+2]) return false;
        }
        return true;
    }
};

// Conservative copy boxes include a one-pixel apron. Two CT24 strips that
// share an unclipped invariant edge have exclusive raster sample ownership,
// even when that edge falls directly on a sample center.
bool adjacent_screen_strips(const OwnedScene &scene,const OwnedScene::Draw &a,const OwnedScene::Draw &b);

// Raw Screen triangles use the same xy expression and clip w=1 in vs and
// vs_depth. Complementary halves of an unclipped axis-aligned rectangle
// therefore share one invariant edge, including samples exactly on it.
// Axis alignment keeps the halves disjoint after subpixel rounding as well.
bool adjacent_screen_triangles(const OwnedScene &scene,const OwnedScene::Draw &a,const OwnedScene::Draw &b);

bool replay_held_canvas(At1VkEncoder encoder,At1VkTexture color,const HeldCanvasInk &ink,
                               scene_snapshot_batch::Rect bounds,std::span<const scene_snapshot_batch::Rect> regions);

bool record_motion_seed(At1VkEncoder encoder,const OwnedScene::Seed &seed,
        const ::at1::vulkan_scene::VisualTarget &output,SceneDepth &scratch,scene_snapshot_batch::Rect area={},
        std::optional<scene_snapshot_batch::Rect> previous_suffix={},bool same_depth_revision=false);

} // namespace live
} // namespace ps2::renderer::gpu::hw
