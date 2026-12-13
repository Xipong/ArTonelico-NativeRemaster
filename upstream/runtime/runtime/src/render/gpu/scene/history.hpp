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

inline bool paired_screen_draw(const OwnedScene::Draw &draw,
        std::span<const std::uint32_t,kHwSetup> w,At1VkTexture output) {
    const auto &run=draw.run;
    const auto &look=run.look;
    // A six-vertex FB_ONLY cell is admitted only by the explicit
    // single-sample-owner proof made by the Screen source recorder.
    const bool fb_only_cell=run.vertices==6 && run.snapshot_afail==1 && look.two_pass;
    if (!draw.destination || draw.self_source || draw.material || run.effect ||
        (run.vertices!=3 && !fb_only_cell) || run.shapes!=1 || !look.native_compose || !look.zwrite || !look.ztest ||
        look.hardware_z || look.live_exact_depth || look.fused_afail || look.direct_color || look.mask!=7 ||
        look.scene_rgba8 || look.reads_fork_alpha || look.ct24_sprite || look.ct24_depth_sprite || look.solid_screen ||
        look.surface_rgb || look.captured_band || (look.two_pass && run.snapshot_afail!=1)) return false;
    if (draw.source) {
        // The capture is an independent sampled image. Only the destination
        // RGBA and exact Z are local reads. Keep the native UV chart and TEXA.
        constexpr unsigned textured_fixed=2u|16u;
        constexpr unsigned alternate_filter=65536u|131072u;
        return draw.source!=output && !draw.texture && !look.two_pass && !look.stock_level_zero &&
            look.surface_sampling!=SurfaceSampling::none && w[3]==PSMCT24 && w[6]==PSMZ16S &&
            w[23]==0xffffu && !w[4] && !w[raster_word::attachment] && !w[raster_word::mip_policy] &&
            (w[0]&(textured_fixed|128u|alternate_filter))==textured_fixed &&
            (w[raster_word::source_flags]&~kSurfaceOnlySource)==4096u &&
            w[raster_word::chart+5]==(PSMCT16|kNativeFullRgb) && w[14]==PSMCT16S;
    }
    const bool z16=w[6]==PSMZ16 || (fb_only_cell && w[6]==PSMZ16S);
    // These chart bits only bound/sample the immutable decoded texture.
    constexpr unsigned bounded_source_cells=4u|64u;
    const unsigned charts=fb_only_cell && draw.texture ? bounded_source_cells : 0u;
    return w[3]==PSMCT24 && z16 && w[23]==0xffffu && w[4]==0 &&
        !(w[raster_word::source_flags]&~charts) && !w[raster_word::attachment] && !(w[0]&128u);
}

// Conservative copy boxes include a one-pixel apron. Two CT24 strips that
// share an unclipped invariant edge have exclusive raster sample ownership,
// even when that edge falls directly on a sample center.
bool adjacent_screen_strips(const OwnedScene &scene,const OwnedScene::Draw &a,const OwnedScene::Draw &b);

// Raw Screen triangles use the same xy expression and clip w=1 in vs and
// vs_depth. Test physical coverage rather than the padded copy boxes.
// Keep clipped/effect geometry on the conservative rectangle path.
bool adjacent_screen_triangles(const OwnedScene &scene,const OwnedScene::Draw &a,const OwnedScene::Draw &b);

bool replay_held_canvas(At1VkEncoder encoder,At1VkTexture color,const HeldCanvasInk &ink,
                               scene_snapshot_batch::Rect bounds,std::span<const scene_snapshot_batch::Rect> regions);

bool record_motion_seed(At1VkEncoder encoder,const OwnedScene::Seed &seed,
        const ::at1::vulkan_scene::VisualTarget &output,SceneDepth &scratch,scene_snapshot_batch::Rect area={},
        std::optional<scene_snapshot_batch::Rect> previous_suffix={},bool same_depth_revision=false);

} // namespace live
} // namespace ps2::renderer::gpu::hw
