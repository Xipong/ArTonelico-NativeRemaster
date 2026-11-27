#pragma once

#include "ps2/cpu.hpp"
#include "ps2/scratch_revision.hpp"
#include "at1_ui_coordinates.hpp"
#include "at1_encounter_gauge.hpp"
#include "at1_window_ui.hpp"
#include <cstdint>
#include <array>
#include <cmath>
#include <span>
#include <string>

// JP retail source observations and selected UI producer attribution. Camera
// projection and the wide viewport belong to the native renderer. These hooks
// never change the original projection matrices, registers or clipping planes.
namespace ps2::at1_widescreen {
inline constexpr char kElfSha256[] = "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15";
inline constexpr std::uint32_t kProjection3dObservationPc = 0x003424c0;
inline constexpr std::uint32_t kProjection2dObservationPc = 0x001a2520;

// Fitted 16:9 viewport coordinates STILL use the native 640 x 448 domain.
// Map the UI layer only, never the world/mouse window to an invented 854 width.
// Parent pointer hit tests must apply this inverse (or map both panel edges).
inline constexpr double native_ui_to_screen_x(double x) noexcept { return ::at1::ui_coordinates::source::wide_x(x); }
inline constexpr double screen_to_native_ui_x(double x) noexcept { return ::at1::ui_coordinates::source::original_x(x); }

// The extra apron belongs to early scene culling, not to the visible target
// or the UI transform. Coordinates below are the GS 1/16-pixel projection
// domain; x64 is the native logical position expressed in 1/64 pixels.
namespace scene_cull {
inline constexpr int logical_width = 640;
inline constexpr int logical_height = 448;
inline constexpr int side_apron = 64;
inline constexpr int subpixels = 64;
inline constexpr int source_origin_x16 = 1728 * 16;
inline constexpr int source_origin_y16 = 1824 * 16;
// At 16:9, 10% of drawable width is 8/45 of drawable height.
inline constexpr int vertical_apron_numerator = logical_height * 8;
inline constexpr int vertical_apron_denominator = 45;
// Private clip replay is pure on its bounded stage/CPU copy. Keep its
// work limit separate from the real scheduler budget. On adoption the full
// original charge (including any debt) is restored to the live Cpu.
inline constexpr std::int32_t clip_replay_cycle_limit = 16384;
inline constexpr bool charged_clip_budget(std::int32_t actual, std::int32_t remaining,
                                           std::int32_t &charged) noexcept {
    if (remaining < 0 || remaining >= clip_replay_cycle_limit) return false;
    const auto debt = std::int64_t(actual) - (clip_replay_cycle_limit - remaining);
    if (debt < INT32_MIN) return false;
    charged = static_cast<std::int32_t>(debt);
    return true;
}
inline constexpr std::int64_t x64(std::int32_t projected_x16) noexcept {
    return 3 * (std::int64_t{projected_x16} - source_origin_x16) + 80 * subpixels;
}
inline constexpr bool overlaps(std::int32_t left_x16, std::int32_t right_x16) noexcept {
    return right_x16 >= left_x16 && x64(right_x16) > -side_apron * subpixels &&
           x64(left_x16) < (logical_width + side_apron) * subpixels;
}
inline constexpr bool overlaps(std::int32_t left_x16, std::int32_t right_x16,
                               std::int32_t top_y16, std::int32_t bottom_y16) noexcept {
    constexpr auto apron_y16 = vertical_apron_numerator * 16;
    const auto top = (std::int64_t{top_y16} - source_origin_y16) * vertical_apron_denominator;
    const auto bottom = (std::int64_t{bottom_y16} - source_origin_y16) * vertical_apron_denominator;
    return overlaps(left_x16, right_x16) && bottom_y16 >= top_y16 && bottom > -apron_y16 &&
           top < logical_height * 16 * vertical_apron_denominator + apron_y16;
}
// Mix two symmetric unit side normals. Their difference is the camera's
// horizontal component; only it shrinks. Normalize afterwards for epsilon
// tests in the original clipper. 480 is the width of 4:3 within 640 at 16:9.
inline constexpr double side_mix =
    (1.0 - (0.75 * logical_width) / (logical_width + 2 * side_apron)) / 2;
inline std::array<double, 3> widened_normal(const std::array<double, 3> &side,
                                            const std::array<double, 3> &opposite) noexcept {
    std::array<double, 3> result{};
    for (unsigned i = 0; i < result.size(); ++i)
        result[i] = (1 - side_mix) * side[i] + side_mix * opposite[i];
    const double length = std::hypot(result[0], result[1], result[2]);
    if (length > 0)
        for (double &value : result) value /= length;
    return result;
}
// The original bottom normal is (0,+1024,-224), normalized and
// transformed to the same basis as the depth normal (0,0,-1).
inline std::array<double, 3> widened_bottom_normal(const std::array<double, 3> &bottom,
                                                   const std::array<double, 3> &depth) noexcept {
    const double shift = double(vertical_apron_numerator) /
                         (vertical_apron_denominator * std::hypot(1024., 224.));
    std::array<double, 3> result{};
    for (unsigned i = 0; i < result.size(); ++i) result[i] = bottom[i] + shift * depth[i];
    const double length = std::hypot(result[0], result[1], result[2]);
    if (length > 0)
        for (double &value : result) value /= length;
    return result;
}
} // namespace scene_cull

enum class DisplayAspect : std::uint8_t { unchanged, hor_plus_16_9, native_4_3, unsupported_mixed };
struct FramePresentation {
    std::uint64_t frame_id{}; // zero = invalid/missing frame ownership
    DisplayAspect aspect{DisplayAspect::unchanged};
    std::uint64_t ui_vertices{}, movie_draws{}, scene_observations{};
};

// Private memory for a bounded replay of the authenticated original clip loop.
// The adopted result goes to the producer's ordinary position/ST workspace;
// camera planes, constants and the GIF writer are never patched in guest RAM.
class SceneClipStage {
public:
    static constexpr unsigned capacity = 10;
    std::uint32_t ld32(std::uint32_t address) noexcept;
    std::uint64_t ld64(std::uint32_t address) noexcept;
    void ld128(std::uint32_t address, Reg128 &out) noexcept;
    void st32(std::uint32_t address, std::uint32_t value) noexcept;
    void st64(std::uint32_t address, std::uint64_t value) noexcept;
    void st128(std::uint32_t address, const Reg128 &value) noexcept;
    bool mark_culled() noexcept { culled_=true; return true; }

private:
    friend class Patch;
    template<class T> void read(std::uint32_t address, T &value) noexcept;
    template<class T> void write(std::uint32_t address, const T &value) noexcept;
    std::array<std::uint8_t, 1024> workspace_; // [emit SP - 176, emit SP + 848)
    std::array<Reg128, 8> planes_; // original origins, then normals
    std::uint32_t base_, origin_;
    bool valid_ = true;
    bool culled_ = false;
};

class Patch {
public:
    enum class Q38Step { Begin, Item, W, Gate, Exit, End };
    void observe_q38(const Cpu &, Q38Step) noexcept; // original writer remains read-only to this hook
    // EE owner only: AFTER load_elf, BEFORE boot/guest execution. Verifies the
    // complete ELF hash and original RAM witnesses without changing guest data.
    // Default is disabled; no hot toggle, state restore or warm ELF reload.
    bool bind_cold_boot(std::span<const std::uint8_t> elf, std::string &error);
    // The installed field HUD needs its original source, not Hor+ projection.
    bool bind_encounter_cold_boot(std::span<const std::uint8_t> elf, std::string &error);
    bool enabled() const noexcept { return enabled_; }
    bool native_ui_active() const noexcept { return compose_ui(); }
    bool try_scene_side_clip(Cpu &, bool (*replay)(Cpu &, SceneClipStage &) noexcept) noexcept;
    void finish_scene_side_clip(Cpu &) noexcept;
    // 157394 has already projected the four original vertices. Only its
    // decorative-list aperture rejection may proceed to the unchanged GIF writer.
    bool native_decor_quad_visible(const Cpu &) noexcept;
    Reg128 native_backdrop_tag(const Cpu &, Reg128) noexcept;
    std::uint64_t observation_3d_hits() const noexcept { return hits_3d_; }
    std::uint64_t observation_2d_hits() const noexcept { return hits_2d_; }

    std::uint64_t native_encounter_packet_tails() const noexcept {return native_encounter_packet_tails_;}

    // Read-only markers at the original projection consumers. All source
    // instructions run unchanged; the marker owns no guest camera or matrix.
    // Native presentation uses frame-owned activity to leave a completed FMV.
    void observe_projection_3d(const Cpu &cpu) noexcept;
    void observe_projection_2d(const Cpu &cpu) noexcept;

    // Host visibility for the three source-bound scene-actor sprite arms.
    // Called only after the original projector rejected a component. This
    // replaces its horizontal viewport decision, never its projection, W/Y
    // tests, source registers or XYZ operands. Successful admission lets the
    // original material setup and packet writer run once for the native view.
    bool native_sprite_visible(const Cpu &, std::uint32_t continuation) noexcept;

    // The model manager has a separate eight-corner viewport test. Inspect its
    // completed bounds after the original return; keep r2 and all source data.
    bool native_model_visible(const Cpu &, std::uint32_t continuation) noexcept;

    // Transient admission for the retail sorted draw list. The high bit of a
    // temporary sort entry identifies a native-only draw even after a yield.
    static constexpr std::uint32_t sorted_model_tag = 1u << 31;
    void begin_sorted_models(const Cpu &) noexcept;
    void observe_sorted_model(const Cpu &) noexcept;
    void seal_sorted_models(const Cpu &) noexcept;
    std::uint32_t sorted_model_depth(const Cpu &) const noexcept;
    bool draw_sorted_model(const Cpu &) noexcept;

    // EE owner ONLY, once around the packets belonging to one host frame.
    // No active frame => all NEW composition hooks are inert. IDs are positive
    // and strictly increasing; a bad begin retires the previous open frame.
    bool begin_frame(std::uint64_t frame_id) noexcept;
    FramePresentation finish_frame(std::uint64_t frame_id) noexcept;

    // Read-only observers beside original XYZ stores. Return values describe
    // host display geometry only; NEVER store them back into source packets.
    // Exact style-0 body/fill, name-frame/image and ordinary-tail resources;
    // no global sprite/portrait heuristic. See the bounded consumer coverage.
    std::uint64_t panel_xyz(std::uint32_t sprite, std::uint64_t xyz) noexcept;
    // Dynamic generic-list icons and alternate numeric font use exact saved
    // caller/template witnesses, never a global shared-atlas classification.
    std::uint64_t panel_xyz(const Cpu &, std::uint32_t sprite, std::uint64_t xyz) noexcept;
    // Complete category producer observation with the original stores retained.
    std::uint64_t category_panel_xyz(const Cpu &, std::uint32_t sprite, std::uint64_t xyz) noexcept;
    std::uint64_t category_arrow_xyz(const Cpu &, std::uint64_t xyz) noexcept;
    void category_arrow_quad(const Cpu &) noexcept;
    // Actual category highlight endpoints, consumed once by each source row.
    void begin_category_capture() noexcept;
    bool consume_category_row(std::uint32_t x, std::uint32_t y,
                              std::uint32_t width) noexcept;
    // EE-only, bounded draw witness. Start at a proven list draw, consume once
    // after its source row renderer returns. Unknown/old producer stays closed.
    void begin_list_capture() noexcept;
    bool consume_list_row(std::uint32_t atlas, std::uint32_t x,
                          std::uint32_t y, std::uint32_t width, std::uint32_t height) noexcept;
    // Shop selected highlight: actual nine-patch endpoint witness, not a hitmap.
    void begin_shop_capture(std::uint32_t owner) noexcept;
    bool consume_shop_row(std::uint32_t descriptor,std::uint32_t x,std::uint32_t y,
                          std::uint32_t width,std::uint32_t height) noexcept;
    bool consume_shop_draw(std::uint32_t owner,unsigned selected_row) noexcept;
    // Exact type14 emitted frame proof, sealed only after the complete card draw.
    void begin_party_capture(std::uint32_t grid) noexcept;
    bool consume_party_frame(std::uint32_t card,std::uint32_t x,std::uint32_t y,
                             std::uint32_t width,std::uint32_t height) noexcept;
    bool seal_party_card(const Cpu&) noexcept;
    bool consume_party_grid(std::uint32_t grid,std::uint32_t visible_mask) noexcept;
    std::uint64_t party_panel_xyz(const Cpu&, std::uint32_t sprite, std::uint64_t xyz) noexcept;
    std::uint64_t party_number_xyz(const Cpu&, std::uint64_t xyz) noexcept;
    std::uint64_t party_bar_xyz(const Cpu&, std::uint64_t xyz) noexcept;
    // AFTER the unchanged original XYZ store. The source witness is independent
    // of the widescreen preference; placement belongs to the native renderer.
    // The pinned encounter caller prepares the whole family before entering
    // the old list renderer. Bind that immutable input to its own endpoints.
    void bind_prepared_encounter(const Cpu &,const at1_encounter_gauge::PreparedDraw *,bool synchronous) noexcept;
    // End of the synchronous list call, while all of its tail stores are
    // still unsubmitted; a yielded or incomplete invocation cannot commit.
    void finish_prepared_encounter(const Cpu &) noexcept;
    // Exact type-0 AT_ENCOUNT leaf. Material setup, queue reservation and any
    // yield already happened on the retail route; a refusal writes nothing.
    bool emit_encounter_packet_tail(Cpu &) noexcept;
    // Native layout for one prepared type-0 record; original call stays put.
    bool prepare_encounter_tint(Cpu &) noexcept;
    std::uint64_t native_encounter_tints() const noexcept {return native_encounter_tints_;}
    bool prepare_encounter_type0(Cpu &) noexcept;
    std::uint64_t native_encounter_type0_layouts() const noexcept {return native_encounter_type0_layouts_;}
    void hud_panel_store(const Cpu&,std::uint32_t sprite,std::uint32_t address,std::uint64_t original) noexcept;
    // Original 1251C0 entry / 125604 return, shared by both ordinary roots.
    void begin_portrait(const Cpu&) noexcept;
    void portrait_packet_store(const Cpu&, unsigned kind) noexcept;
    void finish_portrait(const Cpu&) noexcept;
    void hud_number_store(const Cpu&,std::uint32_t address,std::uint64_t original) noexcept;
    void hud_bar_store(const Cpu&,std::uint32_t address,std::uint64_t original) noexcept;
    std::uint64_t list_number_xyz(const Cpu &, std::uint64_t xyz) noexcept;
    std::uint64_t text_xyz(std::uint64_t xyz) noexcept;

    // Only cache-miss rectangle called by native text 1320a4 -> 13288c.
    // Packed GIF XYZ2 uses X/Y/Z in separate 32-bit lanes, not reglist packing.
    void observe_text_cache_miss(const Cpu &cpu) noexcept;

    // PRE 14D554: common movie strip packet is built, immediately BEFORE its
    // queue submission (10694c). Survives native yields between strips without
    // guessed player cleanup, IPU heuristics or a cross-thread global toggle.
    void movie_packet() noexcept;
    bool take_movie_packet() noexcept {
        const bool observed = movie_observed_;
        movie_observed_ = false;
        return observed;
    }

private:
    struct PortraitInput {
        const Cpu *cpu{};
        std::uint64_t invocation{}, frame{}, epoch{};
        ::at1::ui_coordinates::DisplayMetrics display{};
        std::uint32_t owner{}, caller{}, slot{}, portrait{}, stone{};
        unsigned side{}, portraits{}, stones{}, next{};
        scratch_revision::Snapshot last_packet{};
        std::uint64_t last_first{}, last_second{};
    };
    PortraitInput portrait_input_{};
    bool observe_portrait_part(const Cpu &, unsigned kind, unsigned base) noexcept;
    static bool stage_portrait(const PortraitInput &, unsigned ordinal, scratch_revision::Snapshot,
                               std::uint64_t first, std::uint64_t second) noexcept;
    struct EncounterInput {
        at1_encounter_gauge::PreparedDraw draw{};
        std::uint32_t caller_stack{};
        std::uint64_t frame{}, epoch{};
    };
    EncounterInput encounter_input_{};
    struct EncounterWindow {
        ::at1::window_ui::Canvas canvas;
        std::array<scratch_revision::Snapshot,3> packets{};
        const Cpu *cpu{};
        std::uint32_t context{}, first{}, used{};
        unsigned count{};
    };
    EncounterWindow encounter_window_{};
    bool encounter_native_bound_{};
    bool encounter_movie() const noexcept { return enabled_ ? frame_movies_ != 0 : movie_observed_; }
    std::uint64_t native_encounter_packet_tails_{}, native_encounter_type0_layouts_{};
    std::uint64_t native_encounter_tints_{};
    const at1_encounter_gauge::PreparedSprite *encounter_type0_source(const Cpu &) const noexcept;
    bool prepared_encounter_xyz(std::uint32_t stack,std::uint32_t sprite,
                                std::uint64_t &xyz) const noexcept;
    struct SortedModel { std::uint32_t object{}, depth{}; };
    struct SortedModels {
        const Cpu *cpu{};
        std::uint32_t stack{}, list{}, count{}, entries{};
        bool source_depths{};
    };
    bool owns_sorted_models(const Cpu &) const noexcept;
    SortedModels sorted_models_{};
    std::array<SortedModel,4096> sorted_candidates_{};
    struct EndpointPair { std::uint32_t first{}, second{}; unsigned count{}; };
    std::array<EndpointPair,9> shop_endpoints_{};
    std::uint32_t shop_owner_{},shop_recording_{},shop_rows_{};
    std::uint64_t shop_epoch_{};
    bool shop_failed_{};
    std::array<EndpointPair,10> party_endpoints_{};
    std::uint32_t party_grid_{},party_recording_{},party_frames_{},party_sealed_{};
    bool party_failed_{};
    std::array<EndpointPair,9> list_endpoints_{};
    std::array<EndpointPair,3> category_endpoints_{};
    bool enabled_{};
    bool movie_observed_{};
    std::uint64_t hits_3d_{}, hits_2d_{};
    std::uint64_t last_frame_{}, active_frame_{}, frame_ui_{}, frame_movies_{}, frame_scene_{};
    bool compose_ui() const noexcept { return enabled_ && active_frame_ && !frame_movies_; }
};

// One instance shared by host startup and direct generated-label hooks.
Patch &session() noexcept;
} // namespace ps2::at1_widescreen



