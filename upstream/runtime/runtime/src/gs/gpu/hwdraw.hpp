#pragma once
#include <bitset>
// Native PC scene resources and ordered submission into the GPU command stream.
#include <webgpu/webgpu.h>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <functional>
#include <memory>
#include <span>
#include "at1/motion_presenter.hpp"
#include "at1/rgb24_title_layer.hpp"
#include "at1_hud_packets.hpp"
#include "at1_scene_source.hpp"

namespace at1::native_ui { struct Canvas; }
namespace at1::effect_author { struct Group; }
namespace at1::hd { struct Image; }
#include "at1_dialogue_scene.hpp"
namespace ps2::gs::gpu::native_ui_bridge { struct Target; }

namespace ps2::gs::gpu::hw {
struct Context {
    WGPUDevice device;
    WGPUQueue queue;
    WGPUBuffer vram, tables, clut;
    WGPUBindGroupLayout layout;
    std::uint32_t scale;
    const char *source_memory_shader;
    bool parallel_material_startup = false; // opt in only on the known Vulkan C-ABI path
    bool localized_title_rgba8 = false;
    void (*drain_pending_submit)() = nullptr; // synchronous callers have no worker to drain
    bool discrete_adapter = false;
    bool (*motion_allocation_idle)() = nullptr; // no concurrent optional Finish during device-global scopes
};
bool try_motion_allocation(const std::function<bool()> &allocate);

inline constexpr unsigned kWorldUniformBytes = 352;
inline constexpr unsigned kScenePortraitLimit = at1::hud_packets::capacity / 2;
struct ScenePortrait {
    std::uint32_t primitive; // original shape ordinal, never a compacted index
    at1::hud_packets::Vertex source; // copied from the exact admitted XYZ pair
};

// Scene-only sideband. The producer owns the ordered roster, not the atlas,
// and must close it at the end of the same authenticated draw invocation.
struct ScenePartyTicket {
    std::uint64_t invocation{}, frame{}, epoch{};
    at1::ui_coordinates::DisplayMetrics display{};
    bool operator==(const ScenePartyTicket &) const = default;
};
struct ScenePartyPart {
    ScenePartyTicket ticket;
    std::uint32_t ordinal{};
    bool card{}; // distinguish party chrome/ink from the Burst gauge in the union
};
struct ScenePartySprite {
    std::uint32_t primitive;
    ScenePartyPart part;
};
using ScenePartyParam = std::array<std::uint32_t, 64>; // matches the existing 256-byte uniform stride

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

// The GS submit owner certifies the exact CT16 contents visible to this batch.
// View covers the full logical rectangle at (0,0), at an independent physical
// width/height. R/G hold the low/high bytes of packed CT16 in RGBA8Unorm.
// The submit owner keeps the view alive through encoding and must order every
// write of a reused view after all consumers of its previous generation.
struct NativeEffect {
    WGPUTextureView view = nullptr;
    std::uint64_t generation = 0; // zero is absent; never an address-based key
    std::uint32_t tbp = 0, tbw = 0, width = 0, height = 0; // guest TEX0 layout
    std::uint32_t psm = 2; // PSMCT16; producer must explicitly opt into the CT16S layout
    bool operator==(const NativeEffect &) const = default;
};

enum class TitleLayer { none, begin, end, whole };
// Private scene-arena material tags. They are not DDS format codes.
inline constexpr std::uint32_t kOwnedRgba = 0x204u;
inline constexpr std::uint32_t kOwnedFmvRgba = 0x404u;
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
    bool surface_strips = false;
    NativeEffect native_effect{};
    TitleLayer title_layer{}; // the authenticated title transaction, not an arbitrary replacement material
    bool wide_only = false; // GS clipped the entire draw; its PC-only work never writes canonical VRAM
    std::span<const ScenePartySprite> party{};
    bool party_ordinals_valid = true;
    bool audit_wide = false; // actual ingress frame is in the existing scene-audit window
    std::span<const std::uint32_t> mipmaps{}; // eight immutable TEX1/level words per setup
    std::optional<::at1::wgpu_scene::RGB24WholeLayer> title_coat;
    std::uint32_t actor_tip_ordinal=~0u;
    std::uint64_t actor_tip_source{}, actor_tip_serial{};
    std::uint32_t actor_tip_slot{};
    std::span<const ScenePortrait> pointer_parts{}; // passive source group, no draw suppression
    bool pointer_ordinals_valid=true;
    std::uint64_t input_source{}; // ordered GS source token, independent of EE progress
};
inline constexpr std::uint32_t kSceneStaticTexture = 0x800u; // whole stock texture has no rendered subpixels
inline constexpr std::uint32_t kSceneStaticSprite = 0x1000u; // authored unit sprite samples are certified host uploads
inline constexpr std::uint32_t kSceneRenderedTexture = 0x2000u; // native sampler provenance at compatibility 1x, not a GS sampling flag
struct SceneDisplay {
    std::uint32_t fbp, fbw, psm, dbx, dby, width, height, scratch_at;
    bool halved, overlay;
    std::uint64_t source_frame = 0;
    bool movie_observed = false;
    bool classic_gameplay = false; // ordinary 4:3 source, not an aspect override or a certified FMV
    bool classic_raster = false; // eligible actual scanout; the exact bank must still prove its raster
};
// Sole raster owner, also used offscreen. Source-memory conversion keeps its
// separate transfer/scanout ABI and never draws a primitive.
bool scene_init(Context &ctx);
// Keep source capability separate from the requested centered X projection.
// The legacy overload retains the exact 4:3 and 16:9 charts.
void scene_extent(std::uint32_t width, std::uint32_t height, std::uint32_t logical_w, std::uint32_t logical_h,
                  bool widescreen = false);
void scene_extent(std::uint32_t width, std::uint32_t height, std::uint32_t logical_w, std::uint32_t logical_h,
                  bool widescreen, float x_scale);
// Shader parameter ABI: 0 and 1 retain the classic and 16:9 integer paths;
// other values carry the exact positive IEEE-754 projection scale.
constexpr std::uint32_t scene_x_projection(float x_scale) noexcept {
    return x_scale == 1.0f ? 0u : x_scale == 0.75f ? 1u : std::bit_cast<std::uint32_t>(x_scale);
}
// Raw projected geometry may be visible in the native view even when the
// canonical GS scissor rejects it. No GS command or guest state is modified.
bool scene_unclipped_visible(const std::uint32_t *setup, const std::uint32_t *primitive, int portrait_dx = 0,
                             const char **refusal = nullptr);
enum class WideRefusal { visibility, owner, scene };
void scene_audit_wide_refusal(WideRefusal stage, const char *reason, std::uint64_t ingress_frame,
                              std::uint32_t command, const std::array<std::uint32_t,5> &requested);

FringePosition scene_fringe_position(const FringeMaterial &material, const std::uint32_t *prefix_setup = nullptr);

// hd_table is a word offset into this submit's immutable arena. The normal
// planner has already authenticated the uploaded source and chosen the DDS.
void scene_batch(const SceneBatch &b, bool mipmapped, std::uint32_t hd_table = ~0u,
                 std::span<const std::uint32_t> arena = {});

// Direct source-resource submission. Local geometry belongs to the location,
// independently of camera samples and presentation targets. Material words are
// imported once into native material storage; they are never raster commands.
struct SceneWorldDraw {
    scene_source::WorldDraw object;
    std::array<std::uint32_t,40> setup{};
    std::array<std::uint32_t,8> mipmaps{};
    std::array<std::uint32_t,2> xy_offset{};
    std::shared_ptr<const ::at1::hd::Image> replacement;
    std::array<std::uint32_t,4> replacement_rect{};
    std::uint64_t replacement_generation{};
    bool static_texture{};
};
void scene_world_draw(const SceneWorldDraw &);
void scene_world_prepare(const scene_source::WorldMeshResource &);
void scene_world_uv_prepare(std::shared_ptr<scene_source::WorldUvValue>);
bool scene_world_uv_resolve(std::span<const std::shared_ptr<scene_source::WorldUvValue>>,
                           std::span<std::array<std::uint32_t,2>>);
// Release the owner's meshes/materials at the actual location/resource unload.
// In-flight source and sampled frames retain their immutable GPU allocations.
void scene_world_retire(std::uint64_t lifetime);
void scene_world_retire_range(std::uint32_t begin,std::uint32_t bytes);

// Exact source-memory writes are imported at their ordered command boundary.
// The first eight upload words describe the destination; formats preserve
// physical halfword, byte and nibble lanes in every aliased native target.
using SceneUploadParams = std::uint32_t (*)(const std::initializer_list<std::uint32_t> &);
enum class SceneUploadOrigin { unproved, host_bytes };
void scene_begin_uploads();
void scene_end_uploads();
void scene_writer(std::uint64_t lo, std::uint64_t hi, std::uint32_t psm = ~0u,
                  const std::uint32_t *upload = nullptr, SceneUploadParams params = nullptr,
                  SceneUploadOrigin origin = SceneUploadOrigin::unproved);
// Output clip in physical samples and the logical viewport that maps to them.
struct SceneCanvas {
    std::uint32_t x = 0, y = 0, width = 0, height = 0, logical_w = 0, logical_h = 0;
    bool widescreen = false;
    std::uint32_t source_x = 0, source_y = 0;
    float x_scale = 1.0f;
};
SceneCanvas scene_canvas(const native_ui_bridge::Target &target, const at1::native_ui::Canvas &canvas,
                         std::uint32_t param_offset);
SceneCanvas scene_canvas(const native_ui_bridge::Target &target, const at1::native_ui::Canvas &canvas,
                         std::uint32_t param_offset, const ScenePartyPart *party);
void scene_party_finish(const ScenePartyTicket &ticket, unsigned count);
void scene_party_finish_source(std::uint64_t frame, bool wide);
// Begin/end follow the complete authenticated AOT draw. Canonical commands
// and attachment contents stay valid if collection cannot be moved as a unit.
bool scene_dialogue_begin(const at1::dialogue_scene::Ticket &ticket);
struct SceneDialogueNativeCommands {
    // Original command indexes in a suffix containing only native draws and
    // canvases. No packed writes, CLUT loads or other ordered resources.
    std::uint32_t first{}, end{};
};
at1::dialogue_scene::Receipt scene_dialogue_end(const at1::dialogue_scene::Ticket &ticket,
    std::span<ScenePartyParam> params, SceneDialogueNativeCommands commands={});
void scene_dialogue_cancel();
void scene_dialogue_retire();
at1::dialogue_scene::Receipt scene_dialogue_selected();

struct ScenePicture {
    std::uint32_t width = 0, height = 0, triangles = 0, rgba8_draws = 0, sprites = 0, canvases = 0;
    const char *reason = "no eligible scene content";
    std::uint32_t detail[6]{};
    std::uint32_t ct16_effects = 0;
    std::uint64_t audit_bank = 0; // render attachment generation, not source frame
};
// Sprite-only promotion requires a wide-source decision, an authenticated
// classic title, or a complete clear-owned raster for actual 4:3 scanout.
ScenePicture scene_picture(const SceneDisplay &d, bool non_movie_source = false, bool audit = false);
void scene_seal(WGPUBuffer pixels, std::uint32_t pitch_bytes);
// Immutable color of the exact selected picture. The lease keeps its view
// alive through delayed presents; later writers detach before changing it.
struct SceneTexture {
    WGPUTextureView view{};
    std::shared_ptr<const void> owner;
    std::uint64_t generation{};
    std::uint32_t width{}, height{};
    WGPUTexture color{}; // same pinned image, for explicit ordered capture
    // Exact source token with a possible typed draw in this seal. Zero proves
    // no candidate; nonzero is not coverage or permission to interpolate.
    std::uint64_t motion_candidate{};
    std::uint64_t encounter_field{}; // authored field-camera generation on the sealed color
    at1::dialogue_scene::Receipt dialogue;
    desktop_input::GeometryReceipt geometry;
    explicit operator bool() const { return view && owner && generation; }
};
// A refused destination must not publish a seal or consume one-shot layers.
using SceneTextureDestination = bool (*)(WGPUTextureView, void *);
SceneTexture scene_seal_texture(SceneTextureDestination destination = nullptr, void *context = nullptr);
void scene_reset(bool source_replaced = false);

void scene_position(std::uint32_t commands);
// Hardware scene attachments at the current source position, not scanout.
// Only the render owner can observe and append to this generation.
struct SceneAttachment {
    WGPUTextureView color{}, depth{};
    std::uint64_t generation{};
    std::uint32_t width{}, height{}, logical_w{}, logical_h{};
    float x_scale{1};
};
SceneAttachment scene_attachment();
struct SceneColorTarget {
    std::uint32_t bp{}, bw{}, psm{}; // GS blocks (256 B), width in 64-texel units, PSM
    bool operator==(const SceneColorTarget &) const = default;
};
// Read-only field owner of the exact GS color target. Never detaches a color
// lease, resumes a bank, reorders operations, or grants permission to draw.
std::uint64_t scene_encounter_field(SceneColorTarget);
// A live attachment with the exact canonical color owner, not merely an
// attachment of the expected size. This does not authorize any write.
SceneAttachment scene_attachment_for_color(SceneColorTarget);
SceneAttachment scene_attachment_for_buffers(SceneColorTarget, std::uint32_t zbp, std::uint32_t zpsm);
// Render owner only, after pending raster and uploads are ordered.
SceneAttachment scene_resume_attachment_for_buffers(SceneColorTarget, std::uint32_t zbp, std::uint32_t zpsm);
bool scene_has_attachment_for_buffers(SceneColorTarget,std::uint32_t zbp,std::uint32_t zpsm);
bool scene_color_write_isolated(SceneColorTarget, std::uint64_t lo, std::uint64_t hi);
bool scene_scratch_write_isolated(std::uint64_t lo, std::uint64_t hi);
bool authored_scene_init(WGPUDevice device,WGPUQueue queue);
void authored_scene_device_reset();
void scene_title_device_reset() noexcept;
bool append_authored_scene(const SceneAttachment &target,const ::at1::effect_author::Group &group);
::at1::wgpu_scene::EffectRenderer &scene_motion_renderer() noexcept;
struct SceneMotionFrame {
    std::uint64_t picture{}, layout{}, continuity{};
    ::at1::wgpu_scene::HeldSceneTarget::Lease target;
    ::at1::effect_author::Group group;
    std::vector<::at1::wgpu_scene::AuthoredPart> parts;
    ::at1::wgpu_scene::MotionScene::Lease scene;
    std::uint64_t held_world_source{}; // last tick in the contiguous confirmed hold of the previous world's color
};
// Render owner only. Capture never changes canonical draw admission, and
// defaults to off. A seal is consumable once, after its command is recorded.
void scene_motion_capture(bool enabled) noexcept;
bool scene_motion_capturing() noexcept;
void scene_motion_audit(std::uint64_t picture) noexcept;
[[nodiscard]] std::optional<SceneMotionFrame> take_scene_motion(std::uint64_t picture,std::uint64_t layout) noexcept;
// This is the encoder callback width, not the per-submit admission limit.
// The consumer hands over only a contiguous run with the same callback,
// target generation and canonical command position. The callback owns pass
// compatibility; it must close any render pass before returning.
inline constexpr std::size_t kSceneAuthoredLimit = 32;
enum class SceneDepthAccess { read_only, may_write };
using RecordSceneWork = void (*)(WGPUCommandEncoder, std::span<const void *const>) noexcept;
// Optional authored work must not force a flush just to find a free slot.
// This is a render-owner preflight only; scene_append still authorizes the target.
bool scene_authored_room();
bool scene_append(std::uint64_t generation, std::shared_ptr<const void> owned, RecordSceneWork record,
                  SceneDepthAccess depth=SceneDepthAccess::may_write,
                  const ::at1::effect_author::Group *recipe=nullptr,
                  std::shared_ptr<const ::at1::wgpu_scene::EffectRenderer::Recording> resident={});
bool scene_pending();
std::size_t pending_world_draws();
bool scene_before(std::uint32_t command);
// Post-planning canonical command classification. An uncovered ordinary
// raster can only be crossed at the exact position of its certified mirror.
// A palette command writes CLUT storage only; only mirrors with no CLUT
// reads can cross it. Everything else (including a renderer-owned source
// producer, replaced raster, transfer, snapshot, or unknown) is a barrier.
enum class SceneCommand { barrier, raster, palette, frozen_raster };
using SceneCommandAt = SceneCommand (*)(std::uint32_t);
void scene_prepare(WGPUBuffer scene_arena);
namespace detail {
// Borrow the submit owner's classifier only during synchronous preparation.
// Keeping the ordinary one-argument boundary also serves standalone painters.
inline thread_local SceneCommandAt scene_command_at = nullptr;
inline thread_local std::span<ScenePartyParam> scene_params;
}
inline void scene_prepare(WGPUBuffer scene_arena, SceneCommandAt command_at,
                          std::span<ScenePartyParam> params = {}) {
    struct Restore {
        SceneCommandAt previous = detail::scene_command_at;
        std::span<ScenePartyParam> previous_params = detail::scene_params;
        ~Restore() { detail::scene_command_at = previous; detail::scene_params = previous_params; }
    } restore;
    detail::scene_command_at = command_at;
    detail::scene_params = params;
    scene_prepare(scene_arena);
}
// Query after encoding preceding native work, even while a pass is open.
bool has_dirty_surfaces();
bool copy_resident_attachment(WGPUCommandEncoder encoder,WGPUComputePassEncoder &pass,unsigned frontier,bool spare,
                         WGPUBuffer scratch,std::uint64_t scratch_bytes,const unsigned *read,const unsigned *write,unsigned scale,
                         const std::bitset<512> &reads,const std::bitset<512> &writes);
bool copy_native_attachment(WGPUCommandEncoder encoder,WGPUComputePassEncoder &pass,WGPUBuffer scratch,
                       const unsigned *read,unsigned scale,const std::bitset<512> &pages);
WGPUBuffer gather_native_palette(WGPUCommandEncoder encoder,WGPUComputePassEncoder &pass,
                                 WGPUBuffer records,unsigned first,unsigned count,unsigned scale,
                                 const std::bitset<512> &pages);
bool dirty_surfaces_touch(const std::bitset<512> &pages);
// Check pending native writers after the already encoded palette frontier.
bool scene_palette_batch_disjoint(std::uint32_t through,const std::bitset<512> &reads);
// Close any open pass, encode the preceding native work, then call at a
// source-memory read/write boundary. Packed bytes are an export of native
// attachments and never an independent raster result.
// With a classified footprint, retain any disjoint dirty alias components.
void export_dirty_surfaces(WGPUCommandEncoder enc, const std::bitset<512> *required_pages=nullptr);
void source_memory_written();
void source_memory_written(const std::bitset<512> &pages);
void source_palette_written(const std::uint32_t *record);
// Encode scene work before the specified canonical command; return the open
// compute pass, if any, so submission keeps both operations in source order.
WGPUComputePassEncoder scene_encode(WGPUCommandEncoder enc, std::uint32_t upto,
                                    WGPUComputePassEncoder pass, WGPUBindGroup scene_data);
// One budget per logical submit. split submits the closed prefix and replaces
// enc, without consuming or resetting pending scene work or source state.
struct SceneEncodeChunks {
    void *context{};
    void (*split)(void *, WGPUCommandEncoder &){};
    unsigned work{};
    // Only the canonical logical submit can carry tagged field lanes across
    // several scene_encode calls. Each split starts a fresh encoder domain.
    unsigned world_field_tag{};
};
// Borrowed submit-arena records in increasing command order, all at or
// before upto. Packed CLUT storage has already been recorded by the caller.
struct ScenePaletteLatch {
    std::uint32_t command;
    const std::uint32_t *record;
};
WGPUComputePassEncoder scene_encode(WGPUCommandEncoder &enc, std::uint32_t upto,
                                    WGPUComputePassEncoder pass, WGPUBindGroup scene_data,
                                    SceneEncodeChunks *chunks,
                                    std::span<const ScenePaletteLatch> palette_latches = {});
void scene_submitted();

extern bool g_memlog;
void memlog_report(void *instance, void *queue, std::uint64_t frame);
inline void memlog_tick(void *instance, void *queue, std::uint64_t frame) {
    if (g_memlog) memlog_report(instance, queue, frame);
}
}
