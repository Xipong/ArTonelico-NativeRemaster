#pragma once

#include "ps2/cpu.hpp"
#include "source_memory_revision.hpp"
#include "at1_ui_coordinates.hpp"
#include "at1_scene_visibility.hpp"
#include "at1_encounter_gauge.hpp"
#include "at1_window_ui.hpp"
#include "at1_hud_source.hpp"
#include "at1_screen_source.hpp"
#include <cstdint>
#include <array>
#include <cmath>
#include <span>
#include <string>

// Native wide scene and UI composition for the authenticated JP retail source.
// The wide viewport is owned by the renderer. The ordinary battle draw may
// fit its derived view before either copy is composed for rendering.
namespace ps2 { class RetailElf; }
namespace ps2::at1_widescreen {
inline constexpr char kElfSha256[] = "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15";
inline constexpr std::uint32_t kProjection3dObservationPc = 0x003424c0;
inline constexpr std::uint32_t kProjection2dObservationPc = 0x001a2520;

// The extra apron belongs to early scene culling, not to the visible target
// or the UI transform. Coordinates below are the GS 1/16-pixel projection
// domain; x64 is the native logical position expressed in 1/64 pixels.
namespace scene_cull {
using at1_scene_visibility::logical_width;
using at1_scene_visibility::logical_height;
using at1_scene_visibility::subpixels;
using at1_scene_visibility::source_origin_x16;
using at1_scene_visibility::source_origin_y16;
using at1_scene_visibility::x64;
using at1_scene_visibility::side_apron;
using at1_scene_visibility::vertical_apron_numerator;
using at1_scene_visibility::vertical_apron_denominator;
inline constexpr bool overlaps(std::int32_t left_x16, std::int32_t right_x16) noexcept {
    return at1_scene_visibility::horizontal_apron(left_x16,right_x16);
}
inline constexpr bool overlaps(std::int32_t left_x16, std::int32_t right_x16,
                               std::int32_t top_y16, std::int32_t bottom_y16) noexcept {
    return at1_scene_visibility::overlaps_apron(left_x16,right_x16,top_y16,bottom_y16);
}
// Mix two symmetric unit side normals. Their difference is the camera's
// horizontal component; only it shrinks. Normalize afterwards for epsilon
// tests in the original clipper. In source pixels the half-aperture is
// (logical_width/2 + side_apron) / x_scale, matching the early bounds test.
inline std::array<double, 3> widened_normal(const std::array<double, 3> &side,
                                            const std::array<double, 3> &opposite,
                                            float x_scale = ::at1::camera::wide_x_scale) noexcept {
    const double side_mix = (1.0 - double(x_scale) * logical_width / (logical_width + 2 * side_apron)) / 2;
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

class Patch {
public:
    // EE owner only: AFTER load_elf, BEFORE boot/guest execution. Verifies the
    // complete ELF hash and original RAM witnesses without changing guest data.
    // Default is disabled; no hot toggle, state restore or warm ELF reload.
    bool bind_cold_boot(const RetailElf &source, std::string &error);
    bool bind_cold_boot(std::span<const std::uint8_t> elf, std::string &error);
    // The installed field HUD needs its original source, not Hor+ projection.
    bool bind_encounter_cold_boot(const RetailElf &source, std::string &error);
    bool bind_encounter_cold_boot(std::span<const std::uint8_t> elf, std::string &error);
    bool enabled() const noexcept { return enabled_; }
    bool native_ui_active() const noexcept { return compose_ui(); }
    // Resolve both outcomes of the authenticated decorative-list aperture
    // before the unchanged GIF writer. Unavailable proof preserves stock.
    std::uint64_t observation_3d_hits() const noexcept { return hits_3d_; }
    std::uint64_t observation_2d_hits() const noexcept { return hits_2d_; }

    std::uint64_t native_encounter_draws() const noexcept {return native_encounter_draws_;}

    // Read-only markers at the original projection consumers. All source
    // instructions run unchanged; the marker owns no guest camera or matrix.
    // Native presentation uses frame-owned activity to leave a completed FMV.
    void observe_projection_3d(const Cpu &cpu) noexcept;
    void observe_projection_2d(const Cpu &cpu) noexcept;
    void fit_battle_camera(const Cpu &cpu);

    // Native horizontal admission for all three authenticated actor arms.
    // Unknown/incomplete source projections retain the stock decision.
    // No guest projection, W/Y tests, material or packet data are rewritten.
    bool native_sprite_visible(const Cpu &, std::uint32_t continuation) noexcept;

    // EE owner ONLY, once around the packets belonging to one host frame.
    // No active frame => all NEW composition hooks are inert. IDs are positive
    // and strictly increasing; a bad begin retires the previous open frame.
    // Drop old content/capture stamps before beginning a new guest timeline.
    // This does not authorize restoring the other native projection owners.
    void reset_presentation_timeline() noexcept;
    bool begin_frame(std::uint64_t frame_id) noexcept;
    FramePresentation finish_frame(std::uint64_t frame_id) noexcept;

    // Read-only observers beside original XYZ stores. Return values describe
    // host display geometry only; NEVER store them back into source packets.
    // Exact style-0 body/fill, name-frame/image and ordinary-tail resources;
    // no global sprite/portrait heuristic. See the bounded consumer coverage.
    std::uint64_t panel_xyz(std::uint32_t sprite, std::uint64_t xyz) noexcept;
    std::uint64_t category_arrow_xyz(const Cpu &, std::uint64_t xyz) noexcept;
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
    std::uint64_t camp_timer_x(const Cpu &) noexcept;
    void prepare_camp_timer(Cpu &) noexcept;
    std::uint64_t observe_tiled_panel(const Cpu &, std::uint64_t) noexcept;
    // AFTER the unchanged original XYZ store. The source witness is independent
    // of the widescreen preference; placement belongs to the native renderer.
    // The pinned encounter caller prepares the whole family before entering
    // the old list renderer. Bind that immutable input to its own endpoints.
    enum class EncounterAdmission {
        encounter_source_unbound, movie, hud_transport_disabled, prepared_draw, source_ticket_or_stack,
        classic_camp, call_depth, window_unavailable, call_budget, retail_wrapper_or_list_end,
        texture_not_published, field_ui_context, installed_atlas_missing, authored_canvas, admitted
    };
    EncounterAdmission bind_prepared_encounter(const Cpu &,const at1_encounter_gauge::PreparedDraw *,bool synchronous) noexcept;
    // End of the synchronous list call, while all of its tail stores are
    // still unsubmitted; a yielded or incomplete invocation cannot commit.
    void finish_prepared_encounter(Cpu &);
    void prepare_encounter_fill(Cpu &c, unsigned depth, unsigned max_depth) {
        at1_encounter_gauge::prepare_fill(c);
        at1_encounter_gauge::PreparedDraw draw;
        const bool prepared = at1_encounter_gauge::capture_prepared_draw_before_call(c, draw);
        bind_prepared_encounter(c, prepared ? &draw : nullptr, depth < max_depth - 8u);
        c.budget -= 16;
    }
    // Exact type-0 AT_ENCOUNT leaf. Material setup, queue reservation and any
    // yield already happened on the retail route; a refusal writes nothing.
    void submit_screen(Cpu &,screen_source::Draw &);
    // Native layout for one prepared type-0 record; original call stays put.
    bool prepare_encounter_tint(Cpu &) noexcept;
    bool prepare_encounter_type0(Cpu &) noexcept;
    using TitleRows = std::array<::at1::ui_coordinates::RectD,4>;
    void begin_title_rows(std::uint32_t object,bool press_start=false) noexcept;
    TitleRows finish_title_rows(std::uint32_t object) noexcept;
    void screen_draw(Cpu &,std::uint32_t sprite,unsigned kind,screen_source::Draw &);
    // Original 1251C0 entry / 125604 return, shared by both ordinary roots.
    void begin_portrait(const Cpu&) noexcept;
    void portrait_draw(const Cpu&, unsigned kind,screen_source::Draw &) noexcept;
    void finish_portrait(const Cpu&) noexcept;
    static void result_leaf_aperture(const Cpu &,screen_source::Primitive &) noexcept;
    void hud_number_draw(const Cpu &,screen_source::Draw &) noexcept;
    void hud_bar_draw(const Cpu &,screen_source::Draw &) noexcept;
    std::uint64_t text_xyz(std::uint64_t xyz) noexcept;

    // Only cache-miss rectangle called by native text 1320a4 -> 13288c.
    // Packed GIF XYZ2 uses X/Y/Z in separate 32-bit lanes, not reglist packing.
    void observe_text_cache_miss(const Cpu &cpu,unsigned vertices=1) noexcept;
    int field_menu_text_dx16(const Cpu &) const noexcept;
    void text_draw() noexcept { if (compose_ui()) frame_ui_+=2; }

    // PRE 14D554: common movie strip packet is built, immediately BEFORE its
    // queue submission (10694c). Survives native yields between strips without
    // guessed player cleanup, IPU heuristics or a cross-thread global toggle.
    void movie_packet() noexcept;
    struct SourceContent {
        bool movie_packet{}, projected_scene{};
    };
    SourceContent take_source_content() noexcept {
        // A repeated FMV bank remains physical until an original projection
        // establishes gameplay again. Strips take priority in a mixed source.
        if (movie_observed_) projected_scene_ = false;
        else if (projection_observed_) projected_scene_ = true;
        const SourceContent content{movie_observed_, projected_scene_};
        movie_observed_ = projection_observed_ = false;
        return content;
    }

private:
    struct EndpointPair {
        std::uint32_t first{}, second{};
        unsigned count{};
        void append(std::uint64_t xyz,unsigned limit=3) noexcept;
        bool matches(unsigned x,unsigned y,unsigned right,unsigned bottom) const noexcept;
    };
    bool strip_matches(const EndpointPair *,unsigned atlas,unsigned x,unsigned y,unsigned width,unsigned height) const noexcept;

    // Native draws have both endpoints already. Decode the caller once per
    // pair. Original store observers still present one endpoint at a time.
    struct Panel {
        enum Placement { unknown, center, stock, right, battle } placement{};
        EndpointPair *capture{};
        unsigned limit{3};
    };
    Panel panel(std::uint32_t sp,std::uint32_t sprite) noexcept;
    Panel category_panel(std::uint32_t sp,std::uint32_t descriptor,std::uint32_t sprite) noexcept;
    bool centered_number(unsigned sp) noexcept;
    static bool centered_bar(unsigned sp) noexcept;

    source_memory_revision::CachedCheck shop_list_proof_{}, shop_preview_proof_{}, shop_footer_proof_{};
    bool shop_descriptor(std::uint32_t sp,std::uint32_t d,unsigned type) noexcept;
    bool shop_preview_descriptor(std::uint32_t sp,std::uint32_t d,unsigned type) noexcept;
    bool shop_footer_descriptor(std::uint32_t sp,std::uint32_t d) noexcept;

    struct PortraitInput {
        const Cpu *cpu{};
        std::uint64_t invocation{}, frame{}, epoch{};
        ::at1::ui_coordinates::DisplayMetrics display{};
        std::uint32_t owner{}, caller{}, slot{}, portrait{}, stone{};
        unsigned side{}, portraits{}, stones{}, next{};
    };
    PortraitInput portrait_input_{};
    bool observe_portrait_part(const Cpu &,unsigned kind,unsigned base,screen_source::Draw &) noexcept;
    static void portrait_pair(const PortraitInput &,unsigned ordinal,screen_source::Draw &) noexcept;
    // The CPU-only regression constructs a completed group without retail assets.
    friend struct EncounterFinishTest;
    struct EncounterInput {
        at1_encounter_gauge::PreparedDraw draw{};
        std::uint32_t caller_stack{};
        std::uint64_t frame{}, epoch{};
    };
    EncounterInput encounter_input_{};
    struct EncounterWindow {
        ::at1::window_ui::Canvas canvas;
        std::array<screen_source::Draw,3> draws{};
        const Cpu *cpu{};
        std::uint32_t context{};
        unsigned count{};
    };
    EncounterWindow encounter_window_{};
    bool encounter_native_bound_{};
    bool encounter_movie() const noexcept { return enabled_ ? frame_movies_ != 0 : movie_observed_; }
    std::uint64_t native_encounter_draws_{};
    const at1_encounter_gauge::PreparedSprite *encounter_type0_source(const Cpu &) const noexcept;
    bool prepared_encounter_pair(std::uint32_t stack,std::uint32_t sprite,
                                 std::uint64_t first,std::uint64_t second) const noexcept;
    TitleRows title_rows_{};
    std::uint32_t title_object_{};
    unsigned title_row_mask_{};
    bool title_press_start_{};
    std::array<EndpointPair,9> shop_endpoints_{};
    std::uint32_t shop_owner_{},shop_recording_{},shop_rows_{};
    std::uint64_t shop_epoch_{};
    bool shop_failed_{};
    std::array<EndpointPair,10> party_endpoints_{};
    std::uint32_t party_grid_{},party_recording_{},party_frames_{},party_sealed_{};
    bool party_failed_{};
    std::array<EndpointPair,9> list_endpoints_{};
    std::array<EndpointPair,3> category_endpoints_{};
    // Exact ELF bytes anchor the actor check across writes to its retail code.
    std::array<std::uint8_t,0x1158> actor_code_{};
    bool actor_code_matches() noexcept;
    source_memory_revision::CachedCheck actor_code_match_, portrait_code_match_,
        encounter_tint_match_, encounter_layout_match_;
    bool enabled_{};
    bool movie_observed_{}, projection_observed_{}, projected_scene_{};
    std::uint64_t hits_3d_{}, hits_2d_{};
    std::uint64_t last_frame_{}, active_frame_{}, frame_ui_{}, frame_movies_{}, frame_scene_{};
    bool compose_ui() const noexcept { return enabled_ && active_frame_ && !frame_movies_; }
};

// One instance shared by host startup and direct generated-label hooks.
Patch &session() noexcept;
} // namespace ps2::at1_widescreen



