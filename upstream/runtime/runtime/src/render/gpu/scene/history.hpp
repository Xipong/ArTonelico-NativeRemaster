#pragma once

#include "world_material.hpp"
#include <limits>

namespace ps2::renderer::gpu::hw {
namespace live {

namespace local {
bool held_field_material(const OwnedScene::Draw &draw,std::span<const Vtx> vertices,
        const OwnedScene &tape,scene_snapshot_batch::Rect box);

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

// Retired owners keep their old insertion ordinal in the new composition.
// Equal ordinals insert before earlier entries at the same position. Merge
// in source order so replacing a room never shifts the live tape per owner.
void insert_retired_actions(std::vector<OwnedScene::Action> &actions,
        std::vector<std::pair<std::size_t,OwnedScene::Action>> &retired);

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

std::optional<ScreenSpriteRect> screen_sprite_rect(const OwnedScene &scene,const OwnedScene::Draw &draw);

// Conservative copy boxes include a one-pixel apron. Two CT24 strips that
// share an unclipped invariant edge have exclusive raster sample ownership,
// even when that edge falls directly on a sample center.
bool adjacent_screen_strips(const OwnedScene &scene,const OwnedScene::Draw &a,const OwnedScene::Draw &b);

// Raw Screen triangles use the same xy expression and clip w=1 in vs and
// vs_depth. Complementary halves of an unclipped axis-aligned rectangle
// therefore share one invariant edge, including samples exactly on it.
// Axis alignment keeps the halves disjoint after subpixel rounding as well.
bool adjacent_screen_triangles(const OwnedScene &scene,const OwnedScene::Draw &a,const OwnedScene::Draw &b);

// Between observations, later full-color writes at greater Z cover all the
// samples admitted by an earlier write with the same geometry. Keep the
// last depth writer as well when the last color writer has Z masked.
void cull_covered_screen_draws(const OwnedScene &scene,std::span<scene_snapshot_batch::Rect> bounds);

// Both retail opening materials write RGB black and positive zero Z. The
// source-over form has unit weight. CT24 preserves destination alpha even
// when it varies per sample. On a fresh black clear coverage is immaterial.
bool preserves_black_clear(const OwnedScene::Draw &draw,std::span<const Vtx> vertices,
                           std::span<const std::uint32_t,kHwSetup> setup);

// Check the emitted CT24 rectangle: its projection must cover the actual
// drawable, and its RGB must be independent of the preserved alpha and Z.
std::optional<std::array<std::uint8_t,3>> opening_screen_rgb(const OwnedScene::Draw &draw,
        std::span<const Vtx> vertices,std::span<const std::uint32_t,kHwSetup> setup,
        unsigned width,unsigned height,unsigned logical_w,unsigned logical_h);

// A fixed selection owns its action roster and paint receipt. Its published
// Geometry already contains the exact raster vertices, setup words and
// topology. The admission writer alone needs another mutable copy of them.

bool replay_held_canvas(At1VkEncoder encoder,At1VkTexture color,const HeldCanvasInk &ink,
                               scene_snapshot_batch::Rect bounds,std::span<const scene_snapshot_batch::Rect> regions);

bool record_motion_seed(At1VkEncoder encoder,const OwnedScene::Seed &seed,
        const ::at1::vulkan_scene::VisualTarget &output,SceneDepth &scratch,scene_snapshot_batch::Rect area={},
        std::optional<scene_snapshot_batch::Rect> previous_suffix={},bool same_depth_revision=false);

} // namespace live
} // namespace ps2::renderer::gpu::hw
