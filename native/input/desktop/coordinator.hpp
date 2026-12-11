#pragma once
#include "at1_guest_source_ram.hpp"
#include "at1_ui_owner.hpp"
#include "at1_field_pointer.hpp"
#include "at1_extra_source.hpp"
#include "at1_source_title_session.hpp"
#include "at1_source_media.hpp"
#include "at1_interaction_environment.hpp"
#include "at1_draw_evidence_buffer.hpp"
#include "at1_pointer_runtime.hpp"
#include "at1_crafting_pointer.hpp"
#include "at1_dialogue_pointer.hpp"
#include "at1_recipe_pointer.hpp"
#include "at1_items_pointer.hpp"
#include "at1_shop_pointer.hpp"
#include "at1_items_categories.hpp"
#include "at1_items_confirmation.hpp"
#include "at1_items_target.hpp"
#include "at1_battle_pointer.hpp"
#include "at1_system_menu.hpp"
#include "at1_presentation_exchange.hpp"
#include "at1_presented_history.hpp"
#include "at1_hud_source.hpp"
#include "native_input_protocol.hpp"
#include <memory>
#include <utility>
#include <variant>

namespace ps2::at1_desktop_pointer {
// One EE-owned modal coordinator. ONLY on_frame_presented may run on render:
// it queues an ACK, never reads RAM/Cpu or calls a semantic bridge.
class Coordinator {
public:
    using SourceRam = ::at1::source_ui::SourceRamView;
    Coordinator(desktop_input::PointerBridge &, at1_dialogue_pointer::Bridge &);
    bool bind_cold_boot(std::string_view actual_loaded_elf_sha256);
    void cancel(); // unsupported session or ELF replacement; no rebind
    void reset_timeline(std::uint32_t timeline); // same authenticated executable, no inherited owners

    // Clock contract: system::vblank does ++g_frames BEFORE on_vblank. During
    // interval N the AOT wrappers capture with immutable present token N+1.
    // post_present must seal N+1 before any frame_boundary call in that callback;
    // on_frame_submitted then opens N+2. Never retag a last draw at submission.
    // EE source boundary: collection entry, owner transitions and original input.
    void frame_boundary(SourceRam ram);
    void field_observe(Cpu &, std::uint32_t pc);
    void before_instruction(Cpu &, std::uint32_t pc, SourceRam ram);
    // Direct recipe AOT seams; all run on EE. Shared 11e870 stays selector_pressed.
    void items_target_observe(Cpu &, std::uint32_t pc, SourceRam ram);
    void shop_quantity_observe(Cpu &, std::uint32_t pc, SourceRam ram);
    std::uint32_t shop_quantity_pressed(Cpu &, SourceRam ram, std::uint32_t original);
    void shop_observe(Cpu &, std::uint32_t pc, SourceRam ram);
    void items_observe(Cpu &, std::uint32_t pc, SourceRam ram);
    void recipe_observe(Cpu &, at1_recipe_pointer::Seam, SourceRam ram);
    at1_recipe_pointer::Binding recipe_binding() const noexcept { return recipe_.binding(); }
    void battle_observe(Cpu &, at1_battle_pointer::Seam, SourceRam ram);
    void battle_body_draw(const at1_battle_pointer::BodyDraw &, SourceRam ram);
    bool battle_icon_hovered(unsigned stack,unsigned primitive,SourceRam ram);
    void battle_primitive_draw(const at1_battle_pointer::PrimitiveDraw &, SourceRam ram);
    at1_battle_pointer::Binding battle_binding() const noexcept { return battle_identity_; }
    void menu_keyboard_observe(Cpu &, std::uint32_t pc, SourceRam ram = guest_source_ram());
    bool title_idle_complete(const Cpu &c) const noexcept {
        return c.r[15].d[0] != 0 || ld16(c.r[16].w[0]) == 2;
    }
    std::uint32_t selector_pressed(Cpu &, ::at1::source_ui::WritableSourceRamView ram,
                                   std::uint32_t original, bool cancelling = false);
    std::uint32_t battle_ring_read(Cpu &,SourceRam,std::uint32_t,std::uint32_t pc);
    std::uint32_t battle_navigation_pressed(Cpu &,SourceRam,std::uint32_t,bool down);
    void before_draw(Cpu &, SourceRam ram);
    void after_draw(Cpu &, SourceRam ram);
    void finish_balloon(Cpu &,std::uint32_t pc);
    bool native_lifetime(SourceRam ram, std::uint32_t pc, std::uint32_t slot = 0);
    std::uint32_t pressed_read(Cpu &, SourceRam ram, std::uint32_t original);
    // EE immediately BEFORE GS kPresent post, using that job's exact frame ID.
    void on_frame_submitted(SourceRam ram, std::uint64_t frame,
                            bool viewport_matches = true,unsigned playout_ticks = 0);
    // Render AFTER checked actual surface present; success=false for skip/failure.
    bool on_frame_presented(std::uint64_t frame, bool success,
                            bool source_viewport_matches = true, std::uint32_t timeline = 0,
                            desktop_input::GeometryReceipt geometry = {});
    Owner owner() const noexcept { return owner_; } // EE diagnostics only
    at1_crafting_pointer::Binding main_menu_binding() const noexcept;
private:
    void reset_lifetimes();
    void set_environment(bool focused, bool widescreen, std::uint64_t viewport_revision);
    std::uint32_t battle_selector_operand(Cpu &,SourceRam,std::uint32_t,bool,std::uint32_t navigation_pc);
    struct MenuFrame { std::uint32_t stack{}; at1_crafting_pointer::Binding binding{}; };
    struct KeyboardMenuBinding {
        std::uint32_t object{};
        std::uint64_t generation{}, scope{};
        std::uint32_t phase{};
        bool operator==(const KeyboardMenuBinding &) const = default;
    };
    struct ReyvateilBinding {
        KeyboardMenuBinding source{};
        std::uint32_t selected{},level{},resource{},label0{},label1{},label2{},phase{},option{};
        bool operator==(const ReyvateilBinding &) const = default;
    };
    struct GrathnodeBinding {
        KeyboardMenuBinding source{};
        std::uint32_t category{},count{},selected{},item{};
        bool operator==(const GrathnodeBinding &) const = default;
    };
    struct GalleryBinding {
        KeyboardMenuBinding source{};
        std::uint32_t selected{}, resource{};
        bool overlay_hidden{};
        bool operator==(const GalleryBinding &) const = default;
    };
    using FrameworkFrame = ::at1::source_ui::TitleFrameworkWitness;
    struct ShopActions {
        KeyboardMenuBinding equipment;
        at1_shop_pointer::Snapshot shop;
        at1_shop_pointer::QuantitySnapshot quantity;
        at1_shop_pointer::ConfirmationSnapshot shop_confirmation;
        bool shop_valid{}, quantity_valid{}, shop_confirmation_valid{};
    };
    struct TitleActions {
        KeyboardMenuBinding binding;
        std::array<::at1::ui_coordinates::RectD,4> rows{};
        unsigned count{};
        bool operator==(const TitleActions &) const = default;
    };
    struct ExtraPopup {
        KeyboardMenuBinding binding;
        std::array<at1_pointer::Rect, 7> rows{};
        std::array<std::uint8_t, 7> flags{};
        ReyvateilBinding viewer{};
        unsigned count{};
        bool operator==(const ExtraPopup &) const = default;
    };
    struct ItemsActions {
        at1_items_pointer::Snapshot items;
        at1_items_categories::Snapshot item_tabs;
        bool items_empty_valid{}, items_list_valid{}, items_tabs_valid{};
    };
    using MenuPayload = std::variant<at1_pointer::Snapshot, at1_crafting_pointer::Snapshot,
        at1_dialogue_pointer::Snapshot, ShopActions, ItemsActions, TitleActions, ExtraPopup, at1_items_confirmation::Snapshot,
        at1_items_target::Snapshot, at1_recipe_pointer::Snapshot>;
    // Only these menu actions travel with a retained color. Field cameras, battle
    // targets and keyboard-only owners have their own presentation contracts.
    struct MenuActions {
        std::uint64_t frame, epoch;
        Owner owner;
        MenuPayload data;
        bool viewport_matches;

        template<class T, class... Args>
        MenuActions(std::uint64_t frame, std::uint64_t epoch, Owner owner, bool viewport_matches,
                    std::in_place_type_t<T> type, Args&&... args)
            : frame(frame), epoch(epoch), owner(owner), data(type, std::forward<Args>(args)...),
              viewport_matches(viewport_matches) {}
    };
    using MenuImage = std::shared_ptr<const MenuActions>;
    struct Submitted {
        explicit Submitted(std::uint64_t source_frame) : frame(source_frame) {}
        std::uint64_t frame, epoch{};
        Owner owner{};
        bool viewport_matches{true};
        std::variant<std::monostate, MenuImage, KeyboardMenuBinding, GalleryBinding,
            GrathnodeBinding, ReyvateilBinding, at1_field_pointer::Image,
            at1_system_menu::PointerSnapshot, at1_battle_pointer::Snapshot> data;

        template<class T, class... Args>
        T &emplace_menu(Args&&... args) {
            auto actions = std::make_shared<MenuActions>(frame, epoch, owner, viewport_matches,
                std::in_place_type<T>, std::forward<Args>(args)...);
            auto &payload = std::get<T>(actions->data);
            data = std::move(actions);
            return payload;
        }
    };
    void collect_submission(Submitted &, SourceRam ram, bool viewport_matches);
    void publish_geometry(const MenuImage &);
    static bool same_geometry_actions(const MenuActions &, const MenuActions &);
    MenuImage geometry_author_;
    std::uint64_t geometry_actions_revision_{};
    void publish_surface(desktop_input::Surface);
    bool recover_system(std::uint64_t source,bool viewport_matches);
    void present_system(const at1_system_menu::PointerSnapshot &,bool viewport_matches,std::uint64_t equivalent_through);
    bool image_fresh(std::uint64_t) const;
    bool input_fresh(std::uint64_t) const;
    bool take_modal_input(SourceRam, int &pending, bool presented, std::uint64_t picture,
                          desktop_input::PointerCommand &);
    std::uint32_t commit_modal_input(int pending, bool valid, std::uint32_t original);
    desktop_input::GeometryReceipt visible_geometry_;
    std::uint64_t pending_input_frame_{};
    at1_shop_pointer::Binding shop_live_binding(KeyboardMenuBinding) const;
    at1_shop_pointer::Binding shop_confirmation_binding(SourceRam) const;
    at1_shop_pointer::Binding shop_quantity_binding(SourceRam) const;
    at1_shop_pointer::Binding shop_binding(SourceRam) const;
    KeyboardMenuBinding keyboard_menu_binding(SourceRam) const;
    std::uint64_t title_load_scope(SourceRam, std::uint32_t entry_stack) const;
    ::at1::source_ui::TitleSourceContext title_context() const;
    KeyboardMenuBinding title_binding(SourceRam) const;
    std::uint64_t extra_parent_scope(SourceRam,std::uint32_t) const;
    using ExtraChild=::at1::source_ui::ExtraChild;
    using ExtraChildFrame=::at1::source_ui::ExtraChildFrame;
    using ExtraChildSites=::at1::source_ui::ExtraChildSites;
    bool update_extra_child(Cpu &,std::uint32_t,SourceRam,const ExtraChildSites &,ExtraChildFrame &,std::uint64_t &generation);
    void reset_extra();
    KeyboardMenuBinding extra_binding(SourceRam,ExtraChild child=ExtraChild::none) const;
    template<class Rows> struct MediaPage {
        const ::at1::source_ui::MediaMenu &menu;
        std::optional<Rows> (*read_rows)(::at1::source_ui::SourceRamView,unsigned);
        ExtraChildFrame frame{};
        std::uint64_t generation{};
        bool child_pending{};
        Rows rows{};
        KeyboardMenuBinding navigation{};
        ::at1::input::DrawEvidenceBuffer<KeyboardMenuBinding,std::uint32_t> evidence{};
    };
    template<class Rows> KeyboardMenuBinding media_binding(SourceRam,const MediaPage<Rows> &,bool require_map=true) const;
    template<class Rows> void observe_media(Cpu &,std::uint32_t,SourceRam,MediaPage<Rows> &);
    void music_observe(Cpu &,std::uint32_t,SourceRam);
    void menu_window_observe(Cpu &,std::uint32_t,SourceRam);
    void framework_menu_observe(Cpu &,std::uint32_t,SourceRam);
    ReyvateilBinding reyvateil_binding(SourceRam) const;
    void reyvateil_observe(Cpu &,std::uint32_t,SourceRam);
    GrathnodeBinding grathnode_binding(SourceRam) const;
    void grathnode_observe(Cpu &,std::uint32_t,SourceRam);
    GalleryBinding gallery_binding(SourceRam,bool require_map=true) const;
    bool gallery_map_matches(SourceRam) const;
    void gallery_observe(Cpu &,std::uint32_t,SourceRam);
    void movie_observe(Cpu &,std::uint32_t,SourceRam);
    void extra_observe(Cpu &,std::uint32_t,SourceRam);
    void title_observe(Cpu &, std::uint32_t, SourceRam);
    KeyboardMenuBinding save_binding(SourceRam) const;
    void save_observe(Cpu &, std::uint32_t, SourceRam);
    bool clock_ok(std::uint64_t frame) const;
    bool field_unblocked(SourceRam) const;
    bool field_enabled_{};
    at1_field_pointer::Walk field_;
    void begin_collection(std::uint64_t token);
    void refresh(SourceRam ram, bool start_collection = true);
    void handoff(Owner next);
    void revoke_presented(bool end_collection = false);
    void revoke();
    void flush(SourceRam ram);
    void menu_lifetime(Cpu &, std::uint32_t pc, SourceRam ram);
    bool serial(std::uint64_t &value);
    desktop_input::PointerBridge &transport_;
    at1_pointer::ChoiceLifetime choice_;
    at1_dialogue_pointer::Bridge &dialogue_;
    at1_crafting_pointer::Bridge menu_{""};
    at1_pointer::Bridge choice_bridge_{""};
    at1_items_target::Bridge item_target_{""};
    at1_items_target::Snapshot item_target_collected_{},item_target_presented_{};
    bool item_target_collected_valid_{},item_target_presented_valid_{};
    int item_target_pending_{-1};
    at1_items_confirmation::Bridge item_confirm_{""};
    at1_items_confirmation::Snapshot item_confirm_collected_{},item_confirm_presented_{};
    bool item_confirm_collected_valid_{},item_confirm_presented_valid_{};
    int item_confirm_pending_{-1};
    at1_items_categories::Bridge item_tabs_{""};
    at1_items_categories::Snapshot item_tabs_collected_{},item_tabs_presented_{};
    bool item_tabs_collected_valid_{},item_tabs_presented_valid_{};
    desktop_input::PointerCommand items_deferred_{};
    at1_shop_pointer::ConfirmationBridge shop_confirm_{""};
    at1_shop_pointer::ConfirmationSnapshot shop_confirm_collected_{},shop_confirm_presented_{};
    bool shop_confirm_collected_valid_{},shop_confirm_presented_valid_{};
    int shop_confirm_pending_{-1};
    at1_shop_pointer::QuantityBridge quantity_{""};
    at1_shop_pointer::QuantitySnapshot quantity_collected_{},quantity_presented_{},quantity_pending_{};
    bool quantity_collected_valid_{},quantity_presented_valid_{};
    std::uint32_t quantity_operand_{},quantity_stack_{};
    at1_shop_pointer::Bridge shop_{""};
    at1_shop_pointer::Snapshot shop_collected_{},shop_presented_{};
    at1_shop_pointer::Binding shop_identity_{};
    bool shop_collected_valid_{},shop_presented_valid_{},shop_pending_{};
    std::uint64_t shop_pending_frame_{};
    at1_items_pointer::Bridge items_{""};
    at1_items_pointer::Snapshot items_collected_{}, items_presented_{};
    at1_items_pointer::Binding items_identity_{}, items_navigation_{};
    bool items_collected_valid_{}, items_presented_valid_{}, items_pending_{};
    std::uint64_t items_pending_frame_{};
    at1_recipe_pointer::Bridge recipe_{""};
    at1_recipe_pointer::Snapshot recipe_collected_{}, recipe_presented_{};
    at1_recipe_pointer::Binding recipe_identity_{};
    bool recipe_collected_valid_{}, recipe_presented_valid_{}, recipe_pending_{};
    std::uint64_t consumed_recipe_{};
    std::uint32_t recipe_update_sp_{};
    at1_battle_pointer::Bridge battle_{""};
    at1_battle_pointer::Binding battle_identity_{};
    at1_battle_pointer::Snapshot battle_collected_{};
    at1_battle_pointer::SelectorState battle_presented_{};
    // EE-owned bounded history, separate from render's submitted ACK mailbox.
    // A click retains its immutable image even after a newer pulsing sword ACK.
    ::at1::input::PresentedHistory<at1_battle_pointer::Snapshot,3> battle_acked_;
    int hovered_command_{-1};
    std::uint64_t battle_hover_epoch_{};
    bool battle_collected_valid_{}, battle_presented_valid_{}, battle_pending_{};
    std::uint64_t battle_serial_{}, consumed_battle_{};
    std::uint32_t battle_setup_sp_{}, battle_setup_owner_{}, battle_turn_{};
    bool attempted_{}, enabled_{};
    ::at1::input::InteractionEnvironment environment_{};
    std::uint64_t pc_presented_generation_{};
    at1_pointer::Binding choice_navigation_{};
    at1_recipe_pointer::Binding recipe_navigation_{};
    at1_battle_pointer::Binding battle_navigation_{};
    at1_crafting_pointer::Binding main_navigation_{}; // admitted lifetime, not highlight geometry
    std::uint32_t equipment_object_{}, equipment_entry_stack_{};
    bool equipment_ready_{};
    std::uint32_t save_object_{}, save_global_{}, save_entry_stack_{}, save_loop_stack_{}, save_caller_{};
    std::uint64_t save_generation_{}, save_title_scope_{};
    bool save_ready_{};
    std::uint16_t save_mode_{};
    KeyboardMenuBinding save_navigation_{};
    ::at1::input::DrawEvidenceBuffer<KeyboardMenuBinding,std::uint8_t> save_evidence_{};
    ::at1::source_ui::SourceModalSession title_session_{};
    std::uint64_t title_generation_{};
    KeyboardMenuBinding title_navigation_{};
    TitleActions title_collected_{};
    ::at1::input::DrawEvidenceBuffer<KeyboardMenuBinding,std::uint32_t> title_evidence_{};
    ExtraPopup extra_popup_{};
    void capture_extra_popup(const Cpu &,SourceRam);
    ::at1::source_ui::SourceModalSession extra_session_{};
    std::uint64_t extra_generation_{}, extra_parent_scope_{}, cards_extra_scope_{};
    KeyboardMenuBinding extra_navigation_{};
    ::at1::input::DrawEvidenceBuffer<KeyboardMenuBinding,std::uint32_t> extra_evidence_{};
    MediaPage<::at1::source_ui::MusicRows> music_{::at1::source_ui::music_menu,::at1::source_ui::observe_music_rows};
    ExtraChildFrame reyvateil_frame_{};
    std::uint32_t reyvateil_draw_stack_{},reyvateil_draw_context_{};
    std::uint64_t reyvateil_generation_{},reyvateil_detail_scope_{},reyvateil_collected_frame_{},reyvateil_draw_frame_{};
    bool reyvateil_image_entered_{},reyvateil_image_complete_{};
    ReyvateilBinding reyvateil_navigation_{},reyvateil_collected_{},reyvateil_draw_{};
    struct SourceDrawFrame {std::uint32_t stack{};std::uint64_t token{};};
    ExtraChildFrame grathnode_frame_{};
    std::uint64_t grathnode_generation_{};
    GrathnodeBinding grathnode_navigation_{};
    ::at1::input::DrawEvidenceBuffer<GrathnodeBinding,SourceDrawFrame> grathnode_evidence_{};
    ExtraChildFrame gallery_frame_{};
    std::uint32_t gallery_draw_context_{};
    std::uint64_t gallery_generation_{};
    bool gallery_image_entered_{},gallery_image_complete_{},gallery_overlay_complete_{};
    ::at1::source_ui::GalleryRows gallery_rows_{};
    GalleryBinding gallery_navigation_{};
    ::at1::input::DrawEvidenceBuffer<GalleryBinding,SourceDrawFrame> gallery_evidence_{};
    MediaPage<::at1::source_ui::MovieRows> movie_{::at1::source_ui::movie_menu,::at1::source_ui::observe_movie_rows};
    std::uint16_t shop_id_{};
    Owner keyboard_menu_owner_{Owner::none}; // mutually exclusive native stack allocation
    std::uint64_t equipment_generation_{}, framework_serial_{}, equipment_collected_frame_{}, equipment_draw_scope_{};
    std::uint32_t equipment_draw_stack_{};
    KeyboardMenuBinding equipment_navigation_{}, equipment_collected_{}, equipment_draw_binding_{};
    std::array<FrameworkFrame,16> framework_{};
    unsigned framework_depth_{};
    Owner owner_{};
    std::uint64_t epoch_{}, frame_{}, last_submitted_{}, menu_serial_{};
    bool main_cancel_pending_{};
    at1_crafting_pointer::Snapshot main_cancel_image_{};
    std::uint64_t menu_surface_{}, consumed_menu_{}, consumed_choice_{}, collection_token_{};
    at1_pointer::Snapshot choice_collected_{}, choice_presented_{};
    bool choice_collected_valid_{}, choice_presented_valid_{};
    std::uint32_t dialogue_slot_{};
    std::uint64_t dialogue_generation_{};
    // Bound recursion ledger: overflow permanently refuses this cold boot,
    // rather than adopting a stack address as a new lifetime.
    std::array<MenuFrame, 16> menus_{};
    unsigned menu_depth_{};
    at1_crafting_pointer::Snapshot collected_{}, presented_{};
    bool collected_valid_{}, presented_valid_{};
    // Bounded source-author metadata, independent of render targets and FPS.
    static constexpr unsigned input_receipt_capacity=4;
    static constexpr unsigned input_receipt_base=3;
    struct PresentResult {
        bool shown{}, viewport_matches{};
        desktop_input::GeometryReceipt geometry;
    };
    using Exchange = at1_input::PresentationExchange<Submitted, PresentResult, input_receipt_capacity>;
    Exchange presentation_;
};
template<class Rows>
Coordinator::KeyboardMenuBinding Coordinator::media_binding(SourceRam ram,const MediaPage<Rows> &page,bool require_map) const {
    const auto parent=extra_binding(ram,page.menu.sites.child);
    const ::at1::source_ui::MediaSourceContext context{
        page.frame,page.child_pending,framework_depth_,{parent.object,parent.scope,parent.phase},framework_[2]};
    const auto observed=::at1::source_ui::observe_media_source(ram,context,page.menu,page.rows,page.read_rows,require_map);
    return observed?KeyboardMenuBinding{observed->object,page.generation,observed->scope,observed->phase}:KeyboardMenuBinding{};
}

Coordinator &session();
} // namespace ps2::at1_desktop_pointer
