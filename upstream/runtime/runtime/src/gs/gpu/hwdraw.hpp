#pragma once
// Native PC scene resources and ordered submission into the GPU command stream.
#include <webgpu/webgpu.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include "at1_hud_packets.hpp"

namespace at1::native_ui { struct Canvas; }
namespace ps2::gs::gpu::native_ui_bridge { struct Target; }

namespace ps2::gs::gpu::hw {
struct Context {
    WGPUDevice device;
    WGPUQueue queue;
    WGPUBuffer vram, tables, clut;
    WGPUBindGroupLayout layout;
    std::uint32_t scale;
    const char *gs_shader;
};

inline constexpr unsigned kScenePortraitLimit = at1::hud_packets::capacity / 2;
struct ScenePortrait {
    std::uint32_t primitive; // original shape ordinal, never a compacted index
    at1::hud_packets::Vertex source; // copied from the exact admitted XYZ pair
};

// The command owner binds the exact consumed GIF tag to its original
// neighbour and certifies the ordered VRAM writes and actual alpha bound.
// A native target ticket alone proves neither.
struct FringeMaterial {
    std::uint64_t owner{}, revision{}, tex0{}, tex1{};
    std::uint32_t alpha_max{};
    bool ready{};
    bool operator==(const FringeMaterial &) const = default;
};
struct FringePosition {
    FringeMaterial material{};
    std::uint64_t lifetime{}, generation{}, render_generation{};
    std::array<std::uint32_t, 5> target{}; // FBP, FBW, FPSM, ZBP, ZPSM; from the open prefix if not bound
    std::array<std::uint32_t, 4> extent{};
    WGPUTexture color{}, depth{};
    WGPUTextureView color_view{}, depth_view{};
    std::size_t prior_ops{}; // only for the exact same-batch opening path
    bool awaiting_clear{};
    bool operator==(const FringePosition &) const = default;
};
// The live upper sprite carries the canonical upscaled-source hint (0x100).
// Native 4HL reads a separate bitplane even when canonical RGB was rendered.
inline bool fringe_neighbour_sprite(std::uint32_t shape, std::uint32_t psm) {
    return shape == 1 || (shape == 0x101u && psm == 0x24u);
}
struct FringeCandidate {
    FringePosition position;
    FringeMaterial current;
    std::array<std::uint32_t, 40> setup;
    std::array<std::uint32_t, 28> primitive;
};
struct SceneFringe {
    std::uint32_t neighbour; // index in the unmodified original shape list
    FringeCandidate candidate;
};

struct SceneBatch {
    const std::uint32_t *prims;    // 28 words per shape (gpu.cpp's record)
    std::uint32_t prim_count;
    const std::uint32_t *setups;   // 40 words per setup
    std::uint32_t setup_count;
    std::uint32_t fbp, fbw, fpsm, zbp, zpsm;
    bool zte, zwrite;
    int minx, miny, maxx, maxy;
    const std::uint64_t *reads;    // byte ranges (low, high) of the textures the batch reads
    std::uint32_t read_count;
    std::uint64_t frame;
    bool frozen_snapshot = false; // canonical batch shares one pre-draw snapshot
    std::span<const ScenePortrait> portraits{};
    bool portrait_ordinals_valid = true; // false after shape rewrite or sideband overflow
    const SceneFringe *fringe = nullptr; // only after proving the original index survived planning
};
inline constexpr std::uint32_t kSceneStaticTexture = 0x800u; // whole stock texture has no rendered subpixels
inline constexpr std::uint32_t kSceneStaticSprite = 0x1000u; // authored unit sprite samples are certified host uploads
struct SceneDisplay {
    std::uint32_t fbp, fbw, psm, dbx, dby, width, height, scratch_at;
    bool halved, overlay;
    std::uint64_t source_frame = 0;
};
// Presentation-only raster: the canonical painter still executes every GS
// command. Only a complete, clear-owned sequence may replace scanout.
bool scene_init(Context &ctx);
// The GS storage extent is unchanged. A wide native view covers source X
// [-width/6, 7*width/6], retaining vertical FOV and the original pixel aspect.
void scene_extent(std::uint32_t width, std::uint32_t height, std::uint32_t logical_w, std::uint32_t logical_h,
                  bool widescreen = false);
// Raw projected geometry may be visible in the native view even when the
// canonical GS scissor rejects it. No GS command or guest state is modified.
bool scene_unclipped_visible(const std::uint32_t *setup, const std::uint32_t *primitive, int portrait_dx = 0);

FringePosition scene_fringe_position(const FringeMaterial &material, const std::uint32_t *prefix_setup = nullptr);
// hd_table is a word offset into this submit's immutable arena. The normal
// planner has already authenticated the uploaded source and chosen the DDS.
void scene_batch(const SceneBatch &b, bool mipmapped, std::uint32_t hd_table = ~0u,
                 std::span<const std::uint32_t> arena = {});
// Only canonical pixel uploads/copies may supply their exact destination PSM.
// Untyped writes retain whole-word invalidation.
// An upload record's first eight words describe its exact destination. With
// a parameter writer, it also supplies the three words identifying the source
// in the current upload arena/cache. The writer returns a dynamic byte offset.
// Invoke after queuing the canonical write.
using SceneUploadParams = std::uint32_t (*)(const std::initializer_list<std::uint32_t> &);
// One canonical disjoint-upload dispatch. Mirror its exact dirty rectangles
// after that dispatch, before the next command; never batch across a draw.
void scene_begin_uploads();
void scene_end_uploads();
void scene_writer(std::uint64_t lo, std::uint64_t hi, std::uint32_t psm = ~0u,
                  const std::uint32_t *upload = nullptr, SceneUploadParams params = nullptr);
// Output clip in physical samples and the logical viewport that maps to them.
struct SceneCanvas {
    std::uint32_t x = 0, y = 0, width = 0, height = 0, logical_w = 0, logical_h = 0;
    bool widescreen = false;
};
SceneCanvas scene_canvas(const native_ui_bridge::Target &target, const at1::native_ui::Canvas &canvas,
                         std::uint32_t param_offset, std::uint64_t lo, std::uint64_t hi);
struct ScenePicture {
    std::uint32_t width = 0, height = 0, triangles = 0, rgba8_draws = 0, sprites = 0, canvases = 0;
    const char *reason = "no eligible scene content";
    std::uint32_t detail[6]{};
    std::uint32_t ct16_effects = 0;
};
// Sprite-only promotion requires the queued source's non-movie decision.
// Unknown ownership and headless probes cannot promote a sprite-only frame.
ScenePicture scene_picture(const SceneDisplay &d, bool non_movie_source = false, bool audit = false);
void scene_seal(WGPUBuffer pixels, std::uint32_t pitch_bytes);
void scene_reset();

void scene_position(std::uint32_t commands);
bool scene_pending();
bool scene_before(std::uint32_t command);
void scene_prepare(WGPUBuffer scene_arena);
// Encode scene work before the specified canonical command; return the open
// compute pass, if any, so submission keeps both operations in source order.
WGPUComputePassEncoder scene_encode(WGPUCommandEncoder enc, std::uint32_t upto,
                                    WGPUComputePassEncoder pass, WGPUBindGroup scene_data);
void scene_submitted();

extern bool g_memlog;
void memlog_report(void *instance, void *queue, std::uint64_t frame);
inline void memlog_tick(void *instance, void *queue, std::uint64_t frame) {
    if (g_memlog) memlog_report(instance, queue, frame);
}
}
