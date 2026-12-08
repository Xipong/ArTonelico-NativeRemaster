#pragma once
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
#include <memory>
#include <utility>
#include <variant>

namespace desktop_input { struct Surface; }

namespace ps2::at1_desktop_pointer {
// One EE-owned modal coordinator. ONLY on_frame_presented may run on render:
// it queues an ACK, never reads RAM/Cpu or calls a semantic bridge.
class Coordinator {
public:
    Coordinator(desktop_input::PointerBridge &, at1_pointer::Runtime &,
                at1_dialogue_pointer::Bridge &);
    bool bind_cold_boot(std::string_view actual_loaded_elf_sha256);
    void cancel(); // unsupported session or ELF replacement; no rebind
    void reset_timeline(std::uint32_t timeline); // same authenticated executable, no inherited owners

    // Clock contract: system::vblank does ++g_frames BEFORE on_vblank. During
    // interval N the AOT wrappers capture with immutable present token N+1.
    // post_present must seal N+1 before any frame_boundary call in that callback;
    // on_frame_submitted then opens N+2. Never retag a last draw at submission.
    // EE source boundary: collection entry, owner transitions and original input.
    void frame_boundary(std::span<const std::uint8_t> ram);
    void field_observe(Cpu &, std::uint32_t pc, std::span<std::uint8_t> ram);
    void before_instruction(Cpu &, std::uint32_t pc, std::span<const std::uint8_t> ram);
    // Direct recipe AOT seams; all run on EE. Shared 11e870 stays selector_pressed.
    void items_target_observe(Cpu &, std::uint32_t pc, std::span<const std::uint8_t> ram);
    void shop_quantity_observe(Cpu &, std::uint32_t pc, std::span<const std::uint8_t> ram);
    std::uint32_t shop_quantity_pressed(Cpu &, std::span<const std::uint8_t> ram, std::uint32_t original);
    void shop_observe(Cpu &, std::uint32_t pc, std::span<const std::uint8_t> ram);
    void items_observe(Cpu &, std::uint32_t pc, std::span<const std::uint8_t> ram);
    void recipe_observe(Cpu &, at1_recipe_pointer::Seam, std::span<const std::uint8_t> ram);
    at1_recipe_pointer::Binding recipe_binding() const noexcept { return recipe_.binding(); }
    void battle_observe(Cpu &, at1_battle_pointer::Seam, std::span<const std::uint8_t> ram);
    void battle_body_draw(const at1_battle_pointer::BodyDraw &, std::span<const std::uint8_t> ram);
    void battle_primitive_draw(const at1_battle_pointer::PrimitiveDraw &, std::span<const std::uint8_t> ram);
    at1_battle_pointer::Binding battle_binding() const noexcept { return battle_identity_; }
    void menu_keyboard_observe(Cpu &, std::uint32_t pc, std::span<const std::uint8_t> ram);
    std::uint32_t selector_pressed(Cpu &, std::span<std::uint8_t> ram, std::uint32_t original);
    std::uint32_t selector_cancel_pressed(Cpu &, std::span<std::uint8_t> ram, std::uint32_t original);
    std::uint32_t battle_ring_read(Cpu &,std::span<std::uint8_t>,std::uint32_t,std::uint32_t pc);
    std::uint32_t battle_navigation_pressed(Cpu &,std::span<std::uint8_t>,std::uint32_t,bool down);
    void before_draw(Cpu &, std::span<const std::uint8_t> ram);
    void after_draw(Cpu &, std::span<const std::uint8_t> ram);
    void finish_balloon(Cpu &,std::uint32_t pc);
    bool native_lifetime(std::span<const std::uint8_t> ram, std::uint32_t pc, std::uint32_t slot = 0);
    std::uint32_t pressed_read(Cpu &, std::span<const std::uint8_t> ram, std::uint32_t original);
    // EE immediately BEFORE GS kPresent post, using that job's exact frame ID.
    // Do NOT call the old choice Runtime submit/present/set_modal_owner path:
    // it now supplies native lifetimes only; this is the single ACK mailbox.
    void on_frame_submitted(std::span<const std::uint8_t> ram, std::uint64_t frame,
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
    std::uint32_t selector_operand(Cpu &,std::span<std::uint8_t>,std::uint32_t,bool,std::uint32_t navigation_pc=0);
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
    struct FrameworkFrame { std::uint32_t object{}, stack{}; std::uint64_t scope{}; std::uint32_t caller{}, initial_stage{}; };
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
        at1_pointer::Viewport viewport{};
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
        bool viewport_matches{true};

        template<class T, class... Args>
        MenuActions(std::uint64_t frame, std::uint64_t epoch, Owner owner, std::in_place_type_t<T> type, Args&&... args)
            : frame(frame), epoch(epoch), owner(owner), data(type, std::forward<Args>(args)...) {}
    };
    struct Submitted {
        explicit Submitted(std::uint64_t source_frame) : frame(source_frame) {}
        std::uint64_t frame, epoch{};
        Owner owner{};
        bool viewport_matches{true};
        std::variant<std::monostate, MenuActions, KeyboardMenuBinding, GalleryBinding,
            GrathnodeBinding, ReyvateilBinding, at1_field_pointer::Image,
            at1_system_menu::PointerSnapshot, at1_battle_pointer::Snapshot> data;

        template<class T, class... Args>
        T &emplace_menu(Args&&... args) {
            auto &actions = data.emplace<MenuActions>(frame, epoch, owner,
                std::in_place_type<T>, std::forward<Args>(args)...);
            return std::get<T>(actions.data);
        }
        template<class T> const T &menu() const {
            return std::get<T>(std::get<MenuActions>(data).data);
        }
    };
    void collect_submission(Submitted &, std::span<const std::uint8_t> ram, bool viewport_matches);
    void publish_geometry(const MenuActions &);
    static bool same_geometry_actions(const MenuActions &, const MenuActions &);
    std::shared_ptr<const MenuActions> geometry_author_;
    std::uint64_t geometry_actions_revision_{};
    void publish_surface(desktop_input::Surface);
    bool recover_system(std::uint64_t source,bool viewport_matches);
    void present_system(const at1_system_menu::PointerSnapshot &,bool viewport_matches,std::uint64_t equivalent_through);
    bool image_fresh(std::uint64_t) const;
    desktop_input::GeometryReceipt visible_geometry_;
    std::uint64_t pending_input_frame_{};
    at1_shop_pointer::Binding shop_live_binding(KeyboardMenuBinding) const;
    at1_shop_pointer::Binding shop_confirmation_binding(std::span<const std::uint8_t>) const;
    at1_shop_pointer::Binding shop_quantity_binding(std::span<const std::uint8_t>) const;
    at1_shop_pointer::Binding shop_binding(std::span<const std::uint8_t>) const;
    KeyboardMenuBinding keyboard_menu_binding(std::span<const std::uint8_t>) const;
    std::uint64_t title_load_scope(std::span<const std::uint8_t>, std::uint32_t entry_stack) const;
    KeyboardMenuBinding title_binding(std::span<const std::uint8_t>) const;
    std::uint64_t extra_parent_scope(std::span<const std::uint8_t>,std::uint32_t) const;
    using ExtraChild=::at1::source_ui::ExtraChild;
    KeyboardMenuBinding extra_binding(std::span<const std::uint8_t>,ExtraChild child=ExtraChild::none) const;
    KeyboardMenuBinding music_binding(std::span<const std::uint8_t>,bool require_map=true) const;
    void music_observe(Cpu &,std::uint32_t,std::span<const std::uint8_t>);
    void menu_window_observe(Cpu &,std::uint32_t,std::span<const std::uint8_t>);
    void framework_menu_observe(Cpu &,std::uint32_t,std::span<const std::uint8_t>);
    ReyvateilBinding reyvateil_binding(std::span<const std::uint8_t>) const;
    void reyvateil_observe(Cpu &,std::uint32_t,std::span<const std::uint8_t>);
    GrathnodeBinding grathnode_binding(std::span<const std::uint8_t>) const;
    void grathnode_observe(Cpu &,std::uint32_t,std::span<const std::uint8_t>);
    GalleryBinding gallery_binding(std::span<const std::uint8_t>,bool require_map=true) const;
    bool gallery_map_matches(std::span<const std::uint8_t>) const;
    void gallery_observe(Cpu &,std::uint32_t,std::span<const std::uint8_t>);
    KeyboardMenuBinding movie_binding(std::span<const std::uint8_t>,bool require_map=true) const;
    bool movie_map_matches(std::span<const std::uint8_t>) const;
    void movie_observe(Cpu &,std::uint32_t,std::span<const std::uint8_t>);
    void extra_observe(Cpu &,std::uint32_t,std::span<const std::uint8_t>);
    void title_observe(Cpu &, std::uint32_t, std::span<const std::uint8_t>);
    KeyboardMenuBinding save_binding(std::span<const std::uint8_t>) const;
    void save_observe(Cpu &, std::uint32_t, std::span<const std::uint8_t>);
    bool clock_ok(std::uint64_t frame) const;
    bool field_unblocked(std::span<const std::uint8_t>) const;
    bool field_enabled_{};
    at1_field_pointer::Walk field_;
    void refresh(std::span<const std::uint8_t> ram, bool start_collection = true);
    void handoff(Owner next);
    void revoke_presented();
    void revoke();
    void flush(std::span<const std::uint8_t> ram);
    void menu_lifetime(Cpu &, std::uint32_t pc, std::span<const std::uint8_t> ram);
    bool serial(std::uint64_t &value);
    desktop_input::PointerBridge &transport_;
    at1_pointer::Runtime &choice_;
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
    struct ItemDeferred { int action{},x{},y{}; bool valid{}; std::uint64_t frame{},surface{}; };
    ItemDeferred items_deferred_{};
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
    void capture_extra_popup(const Cpu &,std::span<const std::uint8_t>);
    ::at1::source_ui::SourceModalSession extra_session_{};
    std::uint64_t extra_generation_{}, extra_parent_scope_{}, cards_extra_scope_{};
    KeyboardMenuBinding extra_navigation_{};
    ::at1::input::DrawEvidenceBuffer<KeyboardMenuBinding,std::uint32_t> extra_evidence_{};
    std::uint32_t music_object_{},music_entry_stack_{};
    std::uint64_t music_generation_{},music_parent_scope_{};
    bool music_ready_{},music_mapped_{};
    ::at1::source_ui::MusicRows music_rows_{};
    KeyboardMenuBinding music_navigation_{};
    ::at1::input::DrawEvidenceBuffer<KeyboardMenuBinding,std::uint32_t> music_evidence_{};
    std::uint32_t reyvateil_object_{},reyvateil_entry_stack_{},reyvateil_draw_stack_{},reyvateil_draw_context_{};
    std::uint64_t reyvateil_generation_{},reyvateil_detail_scope_{},reyvateil_parent_scope_{},reyvateil_collected_frame_{},reyvateil_draw_frame_{};
    bool reyvateil_ready_{},reyvateil_image_entered_{},reyvateil_image_complete_{};
    ReyvateilBinding reyvateil_navigation_{},reyvateil_collected_{},reyvateil_draw_{};
    struct SourceDrawFrame {std::uint32_t stack{};std::uint64_t token{};};
    std::uint32_t grathnode_object_{},grathnode_entry_stack_{};
    std::uint64_t grathnode_generation_{},grathnode_parent_scope_{};
    bool grathnode_ready_{};
    GrathnodeBinding grathnode_navigation_{};
    ::at1::input::DrawEvidenceBuffer<GrathnodeBinding,SourceDrawFrame> grathnode_evidence_{};
    std::uint32_t gallery_object_{},gallery_entry_stack_{},gallery_draw_context_{};
    std::uint64_t gallery_generation_{},gallery_parent_scope_{};
    bool gallery_ready_{},gallery_mapped_{},gallery_image_entered_{},gallery_image_complete_{},gallery_overlay_complete_{};
    ::at1::source_ui::GalleryRows gallery_rows_{};
    GalleryBinding gallery_navigation_{};
    ::at1::input::DrawEvidenceBuffer<GalleryBinding,SourceDrawFrame> gallery_evidence_{};
    ::at1::source_ui::SourceModalSession movie_session_{};
    std::uint64_t movie_generation_{},movie_parent_scope_{};
    bool movie_mapped_{};
    ::at1::source_ui::MovieRows movie_rows_{};
    KeyboardMenuBinding movie_navigation_{};
    ::at1::input::DrawEvidenceBuffer<KeyboardMenuBinding,std::uint32_t> movie_evidence_{};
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
Coordinator &session();
} // namespace ps2::at1_desktop_pointer










