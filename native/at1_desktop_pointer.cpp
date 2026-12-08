#include "at1_art_trace.hpp"
#include "at1_battle_initiative.hpp"
#include "at1_desktop_pointer.hpp"
#include "at1_camera_projection.hpp"
#include "at1_source_ui.hpp"
#include "at1_source_menu_registry.hpp"
#include "at1_title_source.hpp"
#include "at1_source_ram_view.hpp"
#include "at1_widescreen.hpp"
#include "at1_hud_source.hpp"
#include "at1_field_camera.hpp"
#include "desktop_pointer.hpp"
#include "input_response_qpc.hpp"
#include "ps2/cpu.hpp"
#include "ps2/system.hpp"
#include "ps2/memory.hpp"
#include "ps2/recipe_pointer_setter.hpp"
#include "ps2/items_category_setter.hpp"
#include "ps2/items_confirmation_setter.hpp"
#include "ps2/items_target_setter.hpp"
#include "ps2/battle_pointer_setter.hpp"
#include "at1_input_prompts.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <type_traits>


namespace ps2::at1_desktop_pointer {
namespace {

using ::at1::source_ui::NativeMenuStage;
using ::at1::source_ui::native_menu_spec;

constexpr std::uint32_t menu_words[][2] = {
    {0x2bf4ec,0x340caf30}, {0x2bf064,0x27bdffe0}, {0x2bf544,0x5600000a},
    {0x2bf5b0,0x240f0001}, {0x2bf5dc,0x0040802d}, {0x2bf6ac,0x0c042162},
    {0x2bf6cc,0x019d6821},
};
bool range(std::span<const std::uint8_t> r, std::uint64_t a, unsigned n) {
    return ::at1::source_ui::SourceRamView(r).range(a,n);
}
std::uint32_t u32(std::span<const std::uint8_t> r, std::uint32_t a) {
    return ::at1::source_ui::SourceRamView(r).u32(a);
}
unsigned u16(std::span<const std::uint8_t> r, std::uint32_t a) {
    return ::at1::source_ui::SourceRamView(r).u16(a);
}
bool native_pad_activity(std::span<const std::uint8_t> ram) {
    return at1_pointer::pad_activity(u32(ram,0xadea30),u32(ram,0xadea28));
}
using desktop_input::PointerAction;
bool selects_row(PointerAction action) {
    return action == PointerAction::hover || action == PointerAction::activate;
}

// A motion performs the selector's focus step only. A click independently
// resolves its own position and must pass the bridge's normal release check.
template<class Snapshot, class Resolve>
auto row_action(const desktop_input::PointerCommand &command, const Snapshot &image, Resolve resolve) {
    using Kind = at1_pointer::EventKind;
    using Action = decltype(resolve(at1_pointer::Event{}));
    if (!selects_row(command.action) || command.x < 0 || command.x >= 65536 ||
        command.y < 0 || command.y >= 65536) return Action{};
    const bool hovering = command.action == PointerAction::hover;
    at1_pointer::Event event{hovering ? Kind::move : Kind::primary_down,
        double(command.x), double(command.y), image.frame, image.viewport.revision};
    const auto focus = resolve(event);
    if (hovering || focus.kind != at1_pointer::ActionKind::focus) return focus;
    event.kind = Kind::primary_up;
    return resolve(event);
}
// Resolve a burst against one immutable presented list before changing it.
// A click/cancel at the head is a barrier: it must never be replayed against
// rows shifted by the wheel. The checked setter commits only the final focus.
template<class Resolve>
auto list_scroll_batch(desktop_input::PointerBridge &transport,std::uint64_t frame,
                       std::uint64_t surface,const desktop_input::PointerCommand &first,Resolve resolve) {
    auto action=resolve(first,-1);
    if(action.kind!=at1_pointer::ActionKind::focus)return action;
    desktop_input::PointerCommand next{};
    for(unsigned n=1;n<16 && transport.take(frame,surface,next,true);++n) {
        auto step=resolve(next,action.ordinal);
        if(step.kind==at1_pointer::ActionKind::focus)action=step;
    }
    return action;
}
bool same_choice(const at1_pointer::Snapshot &a, const at1_pointer::Snapshot &b) {
    if (!(a.binding==b.binding) || a.menu!=b.menu || a.count!=b.count || a.viewport.revision!=b.viewport.revision) return false;
    for (int i=0;i<a.count;++i) {
        const auto &x=a.items[i], &y=b.items[i];
        if (x.source!=y.source || x.selectable!=y.selectable || x.confirmable!=y.confirmable ||
            x.rect.left!=y.rect.left || x.rect.top!=y.rect.top ||
            x.rect.right!=y.rect.right || x.rect.bottom!=y.rect.bottom) return false;
    }
    return true;
}
bool same_menu(const at1_crafting_pointer::Snapshot &a, const at1_crafting_pointer::Snapshot &b) {
    if (!(a.binding==b.binding) || a.count!=b.count || a.craft_guard!=b.craft_guard || a.selector_flags!=b.selector_flags ||
        a.viewport.revision!=b.viewport.revision) return false;
    for (int i=0;i<a.count;++i) {
        const auto &x=a.items[i], &y=b.items[i];
        if (x.source!=y.source || x.flags!=y.flags || x.action_id!=y.action_id ||
            x.rect.left!=y.rect.left || x.rect.top!=y.rect.top ||
            x.rect.right!=y.rect.right || x.rect.bottom!=y.rect.bottom) return false;
    }
    return true;
}
}
Coordinator::Coordinator(desktop_input::PointerBridge &t, at1_pointer::Runtime &c,
                         at1_dialogue_pointer::Bridge &d) : transport_(t), choice_(c), dialogue_(d) {}
// Private host lifecycle hook: run_window uses _Exit, so static destructors do
// not close this diagnostic. No public/AOT header or gameplay API is changed.
void finish_diagnostics() {at1_art_trace::finish();}
bool Coordinator::bind_cold_boot(std::string_view hash) {
    if (attempted_) { cancel(); return false; }
    attempted_=true;
    enabled_=choice_.bind_cold_boot(hash);
    dialogue_.bind_boot(enabled_ ? hash : std::string_view{});
    dialogue_.attach(&transport_);
    menu_=at1_crafting_pointer::Bridge(enabled_ ? hash : std::string_view{});
    choice_bridge_=at1_pointer::Bridge(enabled_ ? hash : std::string_view{});
    item_target_=at1_items_target::Bridge(enabled_ ? hash : std::string_view{});
    item_confirm_=at1_items_confirmation::Bridge(enabled_ ? hash : std::string_view{});
    item_tabs_=at1_items_categories::Bridge(enabled_ ? hash : std::string_view{});
    shop_confirm_=at1_shop_pointer::ConfirmationBridge(enabled_ ? hash : std::string_view{});
    quantity_=at1_shop_pointer::QuantityBridge(enabled_ ? hash : std::string_view{});
    shop_=at1_shop_pointer::Bridge(enabled_ ? hash : std::string_view{});
    items_=at1_items_pointer::Bridge(enabled_ ? hash : std::string_view{});
    recipe_=at1_recipe_pointer::Bridge(enabled_ ? hash : std::string_view{});
    battle_=at1_battle_pointer::Bridge(enabled_ ? hash : std::string_view{});
    field_enabled_=enabled_;
    return enabled_;
}
bool Coordinator::serial(std::uint64_t &v) {
    if (v==std::numeric_limits<std::uint64_t>::max()) { cancel(); return false; }
    ++v; return true;
}
void Coordinator::revoke_presented() {
    visible_geometry_.reset();
    // Retiring T must not erase T+1's draw or immutable submission. This is a
    // presentation failure, not a source-owner, focus, or scene transition.
    transport_.clear();
    desktop_input::keyboard_navigation().revoke();
    at1_system_menu::navigation_revoke();at1_system_menu::pointer_revoke();pc_presented_generation_=0;
    title_navigation_={};extra_navigation_={};music_navigation_={};movie_navigation_={};
    items_navigation_={};main_navigation_={};choice_navigation_={};recipe_navigation_={};
    battle_navigation_={};save_navigation_={};equipment_navigation_={};
    grathnode_navigation_={};reyvateil_navigation_={};gallery_navigation_={};
    dialogue_.revoke_presented();
    main_cancel_pending_=false;main_cancel_image_={};menu_.cancel();presented_valid_=false;
    item_target_presented_valid_=item_confirm_presented_valid_=item_tabs_presented_valid_=false;
    item_target_pending_=item_confirm_pending_=-1;items_deferred_={};
    shop_.cancel_actions();items_.cancel_actions();recipe_.cancel_actions();
    shop_confirm_presented_valid_=quantity_presented_valid_=shop_presented_valid_=false;
    shop_confirm_pending_=-1;quantity_operand_=quantity_stack_=0;shop_pending_=false;
    items_presented_valid_=items_pending_=recipe_presented_valid_=recipe_pending_=false;
    recipe_update_sp_=0;
    battle_.cancel();battle_presented_valid_=battle_pending_=false;battle_acked_.clear();
    choice_bridge_.cancel();choice_presented_valid_=false;
}
void Coordinator::revoke() {
    geometry_author_.reset();geometry_actions_revision_=0;
    visible_geometry_.reset();
    ::at1::presented_geometry::cancel();
    field_.reset();
    title_navigation_={};title_evidence_.revoke();
    extra_navigation_={};extra_evidence_.revoke();
    music_navigation_={};music_evidence_.revoke();movie_navigation_={};movie_evidence_.revoke();
    at1_system_menu::navigation_revoke();items_navigation_={};main_navigation_={};choice_navigation_={};recipe_navigation_={};battle_navigation_={};save_navigation_={};save_evidence_.revoke();equipment_navigation_={};equipment_collected_={};equipment_collected_frame_=0;equipment_draw_scope_=0;equipment_draw_binding_={};
    // Release the previous publisher BEFORE another can acquire the shared queue.
    choice_.set_modal_owner(false);
    at1_system_menu::pointer_revoke();pc_presented_generation_=0;
    dialogue_.deactivate();
    if (owner_!=Owner::none) transport_.clear();
    main_cancel_pending_=false; main_cancel_image_={};
    menu_.cancel(); collected_valid_=presented_valid_=false;
    item_target_.cancel();item_target_collected_valid_=item_target_presented_valid_=false;item_target_pending_=-1;
    item_confirm_.cancel();item_confirm_collected_valid_=item_confirm_presented_valid_=false;item_confirm_pending_=-1;
    item_tabs_.cancel(); item_tabs_collected_valid_=item_tabs_presented_valid_=false;items_deferred_={};
    shop_confirm_.cancel();shop_confirm_collected_valid_=shop_confirm_presented_valid_=false;shop_confirm_pending_=-1;
    quantity_.cancel();quantity_collected_valid_=quantity_presented_valid_=false;quantity_operand_=quantity_stack_=0;
    shop_.cancel();shop_collected_valid_=shop_presented_valid_=shop_pending_=false;
    items_.cancel(); items_collected_valid_=items_presented_valid_=items_pending_=false;
    recipe_.cancel(); recipe_collected_valid_=recipe_presented_valid_=recipe_pending_=false;
    recipe_update_sp_=0;
    battle_.reset(); battle_collected_valid_=battle_presented_valid_=battle_pending_=false;
    battle_acked_.clear();
    choice_bridge_.cancel(); choice_collected_valid_=choice_presented_valid_=false;
    collected_={}; presented_={};
    presentation_.clear_pending();
    grathnode_navigation_={};grathnode_evidence_.clear_candidate();
    reyvateil_navigation_={};reyvateil_draw_={};reyvateil_image_entered_=reyvateil_image_complete_=false;
    gallery_navigation_={};gallery_evidence_.clear_candidate();gallery_image_entered_=gallery_image_complete_=gallery_overlay_complete_=false;
}
void Coordinator::handoff(Owner next) {
    if (next==owner_) return;
    revoke(); owner_=next;
    if (!serial(epoch_)) return;
    dialogue_slot_=0; dialogue_generation_=0;
}
void Coordinator::reset_lifetimes() {
    revoke(); item_target_.reset(); owner_=Owner::none;
    // No host input/geometry from the abandoned guest RAM timeline survives.
    transport_.clear(); desktop_input::keyboard_navigation().revoke();
    at1_system_menu::reset_pointer_timeline();
    shop_.bind({});shop_identity_={};
    items_.reset(); items_identity_={};
    menus_={}; menu_depth_=0; recipe_.reset(); recipe_identity_={};
    save_ready_=false;save_object_=save_global_=save_entry_stack_=save_loop_stack_=save_caller_=0;save_title_scope_=0;
    title_session_.reset();
    extra_session_.reset();extra_parent_scope_=cards_extra_scope_=0;music_object_=music_entry_stack_=0;music_parent_scope_=0;music_ready_=music_mapped_=false;movie_session_.reset();movie_parent_scope_=0;movie_mapped_=false;gallery_object_=gallery_entry_stack_=0;gallery_parent_scope_=0;gallery_ready_=gallery_mapped_=false;grathnode_object_=grathnode_entry_stack_=0;grathnode_parent_scope_=0;grathnode_ready_=false;reyvateil_object_=reyvateil_entry_stack_=0;reyvateil_parent_scope_=0;reyvateil_detail_scope_=0;reyvateil_ready_=false;
    framework_={};framework_depth_=0;equipment_object_=equipment_entry_stack_=0;equipment_ready_=false;
    battle_identity_={}; battle_setup_sp_=battle_setup_owner_=battle_turn_=0;
}
void Coordinator::cancel() {
    enabled_=field_enabled_=false;
    reset_lifetimes();
    choice_.cancel(); dialogue_.bind_boot({});
}
void Coordinator::reset_timeline(std::uint32_t timeline) {
    reset_lifetimes();
    transport_.reset_scene_timeline(timeline);
    presentation_.reset_timeline(timeline);
    choice_.reset_timeline(timeline);
    dialogue_.bind_boot(enabled_ ? at1_pointer::retail_sha256 : std::string_view{});
    frame_=collection_token_=last_submitted_=0;
    dialogue_slot_=0; dialogue_generation_=0;
    serial(epoch_);
}
void Coordinator::set_environment(bool focus, bool wide, std::uint64_t revision) {
    const auto next=::at1::input::InteractionEnvironment::capture(focus,wide,revision);
    if (environment_!=next) {
        revoke(); owner_=Owner::none;
        serial(epoch_);
    }
    environment_=next;
}
bool Coordinator::clock_ok(std::uint64_t f) const {
    return f && f<=std::numeric_limits<std::uint32_t>::max() &&
           f==ps2::frame_count() && f==ps2::frames_run();
}
at1_crafting_pointer::Binding Coordinator::main_menu_binding() const noexcept {
    return menu_depth_ ? menus_[menu_depth_-1].binding : at1_crafting_pointer::Binding{};
}
at1_shop_pointer::Binding Coordinator::shop_live_binding(KeyboardMenuBinding b) const {
    // The displayed geometry receipt authenticates aspect before an action.
    // A live Shop owner can supply that receipt in classic and wide layouts.
    if(owner_!=Owner::shop || framework_depth_<2 || !b.object)return {};
    return {b.object,framework_[framework_depth_-1].stack,b.phase,shop_id_,b.generation,b.scope,true};
}
at1_shop_pointer::Binding Coordinator::shop_confirmation_binding(std::span<const std::uint8_t> ram) const {
    if(owner_!=Owner::shop || framework_depth_<2)return {};
    const auto b=keyboard_menu_binding(ram);
    return b.phase==1 || b.phase==7 || b.phase==14 ? shop_live_binding(b) : at1_shop_pointer::Binding{};
}
at1_shop_pointer::Binding Coordinator::shop_quantity_binding(std::span<const std::uint8_t> ram) const {
    if(owner_!=Owner::shop || framework_depth_<2)return {};
    const auto b=keyboard_menu_binding(ram);
    return b.phase==6 || b.phase==13 ? shop_live_binding(b) : at1_shop_pointer::Binding{};
}
at1_shop_pointer::Binding Coordinator::shop_binding(std::span<const std::uint8_t> ram) const {
    if(owner_!=Owner::shop || framework_depth_<2)return {};
    const auto b=keyboard_menu_binding(ram);
    return b.phase==3 || b.phase==10 ? shop_live_binding(b) : at1_shop_pointer::Binding{};
}
Coordinator::KeyboardMenuBinding Coordinator::keyboard_menu_binding(std::span<const std::uint8_t> ram) const {
    const auto o=equipment_object_;
    const bool indexed=keyboard_menu_owner_==Owner::cards;
    const bool formation=keyboard_menu_owner_==Owner::formation;
    const bool shop=keyboard_menu_owner_==Owner::shop;
    const auto *spec=native_menu_spec(keyboard_menu_owner_);
    if (!spec || !equipment_ready_ || !o || !framework_depth_ || !range(ram,o,spec->object_bytes)) return {};
    const auto &top=framework_[framework_depth_-1];
    const auto count=spec->stages.size();
    if (top.object!=o || !top.scope || u32(ram,o+8)!=o ||
        u32(ram,o+28)!=count || u16(ram,o)>=count ||
        !u32(ram,o+1032) || u32(ram,o+1032)>16) return {};
    for(unsigned i=0;i<spec->callbacks.size();++i)
        if(u32(ram,o+12+i*4)!=spec->callbacks[i]) return {};
    if(indexed) {
        const bool extra=cards_extra_scope_!=0;const unsigned base=extra?2:0;
        if(framework_depth_<=base)return {};
        const auto &root=framework_[base];
        if(extra) {
            const auto parent=extra_binding(ram,ExtraChild::cards);
            if(!parent.object||parent.scope!=cards_extra_scope_||std::uint64_t(equipment_entry_stack_)+80!=parent.object||
               u32(ram,equipment_entry_stack_)!=0x2d42fc||u32(ram,equipment_entry_stack_+24)!=0x13cd18)return {};
        }
        if(u32(ram,o+32672)!=(extra?1u:0u)||(extra&&u32(ram,o+32688)!=0x2c6d80)||root.object!=o||root.stack!=o||root.caller!=0x2c6d40||root.initial_stage!=0)return {};
        if(framework_depth_==base+1) {if(u16(ram,o)!=0)return {};}
        else if(framework_depth_==base+2) {
            if(std::uint64_t(top.stack)+80!=o||top.caller!=0x2c66b0||top.initial_stage<1||top.initial_stage>4||
               u16(ram,o)!=top.initial_stage||u32(ram,top.stack+16)!=0x13cd18||u32(ram,top.stack-16)!=0x2c66b0)return {};
        } else return {};
    }
    if(keyboard_menu_owner_==Owner::install) {
        const auto &root=framework_[0];
        if(framework_depth_>5 || root.object!=o || root.stack!=o || root.caller!=0x312478 || root.initial_stage!=0 ||
           u16(ram,o)!=framework_depth_-1 || (u32(ram,o+171224)&512)) return {};
        constexpr std::uint32_t callers[]={0x311170,0x3114ec,0x3118a8,0x311e58};
        constexpr unsigned callback_bytes[]={32,48,48,64}, saved_return[]={16,32,32,48};
        for(unsigned i=1;i<framework_depth_;++i) {
            const auto &parent=framework_[i-1], &child=framework_[i];
            if(child.object!=o || child.initial_stage!=i || child.caller!=callers[i-1] ||
               std::uint64_t(child.stack)+48+callback_bytes[i-1]!=parent.stack ||
               u32(ram,child.stack+saved_return[i-1])!=0x13cd18 || u32(ram,child.stack-16)!=child.caller) return {};
        }
    }
    if(keyboard_menu_owner_==Owner::help) {
        const auto &root=framework_[0];
        if(root.object!=o || std::uint64_t(root.stack)+16!=equipment_entry_stack_ || root.caller!=0x2cd308 || root.initial_stage!=0 ||
           u32(ram,equipment_entry_stack_-8)!=0x2bf404) return {};
        if(framework_depth_==1) { if(u16(ram,o)!=0)return {}; }
        else if(framework_depth_==2) {
            if(std::uint64_t(top.stack)+64!=root.stack || top.caller!=0x2ccf34 || top.initial_stage!=1 || u16(ram,o)!=1 ||
               u32(ram,top.stack+8)!=0x13cd18 || u32(ram,top.stack-16)!=0x2ccf34) return {};
        } else return {};
    }
    if(keyboard_menu_owner_==Owner::song_magic) {
        if(framework_depth_!=1 || top.stack+16!=o || top.caller!=0x2cad90 || top.initial_stage!=0 ||
           u32(ram,o+15488)!=0xffffffffu || u32(ram,o-8)!=0x2cadc0) return {};
    }
    if(formation) {
        const auto &root=framework_[0];
        if(root.object!=o || root.stack!=o || root.caller!=0x2c8b6c || root.initial_stage!=0) return {};
        if(framework_depth_==1) { if(u16(ram,o)!=0)return {}; }
        else if(framework_depth_==2) {
            constexpr std::uint32_t callers[]={0x2c85e0,0x2c8610,0x2c8638};
            if(top.initial_stage<1 || top.initial_stage>3 || std::uint64_t(top.stack)+96!=o ||
               top.caller!=callers[top.initial_stage-1] || u16(ram,o)!=top.initial_stage ||
               u32(ram,top.stack+40)!=0x13cd18 || u32(ram,top.stack-16)!=top.caller) return {};
        } else return {};
    }
    if(shop && ((u16(ram,o)!=1 && u16(ram,o)!=3 && u16(ram,o)!=6 && u16(ram,o)!=7 && u16(ram,o)!=10 && u16(ram,o)!=13 && u16(ram,o)!=14) || u16(ram,o+1038)!=shop_id_))return {};
    if(shop && (u16(ram,o)==6 || u16(ram,o)==13)) {
        constexpr unsigned quantity=73360, numeric=quantity+48;
        if(!(u32(ram,o+quantity+84)&0x10000) || !(u32(ram,o+numeric)&1) ||
           static_cast<std::int32_t>(u32(ram,o+numeric+16))<=0 ||
           static_cast<std::int32_t>(u32(ram,o+numeric+4))<static_cast<std::int32_t>(u32(ram,o+numeric+8)) ||
           static_cast<std::int32_t>(u32(ram,o+numeric+4))>static_cast<std::int32_t>(u32(ram,o+numeric+12)))return {};
    }
    for(unsigned i=0;i<count;++i)
        if(u32(ram,o+32+i*4)!=spec->stages[i].initialize ||
           u32(ram,o+432+i*4)!=spec->stages[i].update) return {};
    return {o,equipment_generation_,top.scope,((shop||indexed||formation||keyboard_menu_owner_==Owner::help||keyboard_menu_owner_==Owner::install)?u16(ram,o):0u)|(indexed&&cards_extra_scope_?(0x10000u|(u32(ram,title_session_.object()+2408)<<20)):0u)};
}
std::uint64_t Coordinator::title_load_scope(std::span<const std::uint8_t> ram, std::uint32_t entry_stack) const {
    const auto &frame=framework_[0];
    const ::at1::source_ui::TitleLoadSourceContext context{
        menu_depth_,framework_depth_,{frame.object,frame.stack,frame.scope,frame.caller,frame.initial_stage}};
    return ::at1::source_ui::observe_title_load_scope(ram,context,entry_stack);
}
Coordinator::KeyboardMenuBinding Coordinator::title_binding(std::span<const std::uint8_t> ram) const {
    const auto &frame=framework_[0];
    const ::at1::source_ui::TitleSourceContext context{
        title_session_.object(),title_session_.entry(),title_session_.ready(),title_session_.child_pending(),
        menu_depth_,framework_depth_,{frame.object,frame.stack,frame.scope,frame.caller,frame.initial_stage}};
    const auto observed=::at1::source_ui::observe_title_source(ram,context);
    return observed?KeyboardMenuBinding{observed->object,title_generation_,observed->scope,observed->phase}:KeyboardMenuBinding{};
}
void Coordinator::title_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d3db0) {
        title_session_.reset();
        if(!menu_depth_&&!framework_depth_&&c.r[31].w[0]==0x14377c&&sp>=2464&&!(sp&15)&&range(ram,sp-2464,2464)) {
            if(!serial(title_generation_))return;
            title_session_.begin(sp-2464,sp);
        }
        revoke();
    } else if(pc==0x2d3e54) {
        title_session_.mark_ready(title_session_.object()&&sp==title_session_.object()&&u32(ram,sp+2448)==0x14377c&&u32(ram,sp+8)==sp);
        revoke();
    } else if(pc==0x2d3e60) {
        if(sp==title_session_.object()){title_session_.end();revoke();}
    } else if(pc==0x2d3c18 || pc==0x2d3d9c) {
        if(title_session_.object()&&c.r[16].w[0]==title_session_.object()&&std::uint64_t(sp)+80==title_session_.object()&&u32(ram,sp+16)==0x13cd18) {
            if(pc==0x2d3c18&&c.r[17].w[0]==1){title_session_.suspend_child();revoke();}
            else if(pc==0x2d3d9c&&title_session_.child_pending()){title_session_.resume_child();revoke();}
        }
    }
    if(pc!=0x2d358c)frame_boundary(ram);
    if(pc==0x2d3504) {
        title_evidence_.clear_candidate();
        at1_widescreen::session().begin_title_rows(0);
        const auto binding=title_binding(ram);
        if(owner_==Owner::title&&binding.object&&c.r[5].w[0]==binding.object&&c.r[31].w[0]==0x13cd50&&std::uint64_t(sp)+48==binding.object) {
            title_evidence_.begin(binding,sp);
            at1_widescreen::session().begin_title_rows(binding.object,binding.phase==1);
        }
    } else if(pc==0x2d358c) {
        const auto binding=title_binding(ram);
        if(owner_==Owner::title&&binding.object&&title_evidence_.candidate()==binding&&c.r[16].w[0]==binding.object&&
           std::uint64_t(sp)+32==title_evidence_.marker()&&u32(ram,sp+16)==0x13cd50) {
            title_evidence_.collect(binding,collection_token_);
            title_collected_={binding,at1_widescreen::session().finish_title_rows(binding.object),binding.phase==1 ? 1u : u32(ram,binding.object+2408)};
        }
        title_evidence_.clear_candidate();
    }
}
std::uint64_t Coordinator::extra_parent_scope(std::span<const std::uint8_t> ram,std::uint32_t entry) const {
    const auto &frame=framework_[0];
    const ::at1::source_ui::TitleSourceContext context{
        title_session_.object(),title_session_.entry(),title_session_.ready(),title_session_.child_pending(),
        menu_depth_,framework_depth_,{frame.object,frame.stack,frame.scope,frame.caller,frame.initial_stage}};
    return ::at1::source_ui::observe_title_extra_scope(ram,context,entry);
}
Coordinator::KeyboardMenuBinding Coordinator::extra_binding(std::span<const std::uint8_t> ram,ExtraChild child) const {
    const auto &title=framework_[0];const auto &frame=framework_[1];
    const ::at1::source_ui::ExtraSourceContext context{
        extra_session_.object(),extra_session_.entry(),extra_session_.ready(),extra_session_.child_pending(),extra_parent_scope_,
        {title_session_.object(),title_session_.entry(),title_session_.ready(),title_session_.child_pending(),menu_depth_,framework_depth_,
         {title.object,title.stack,title.scope,title.caller,title.initial_stage}},
        {frame.object,frame.stack,frame.scope,frame.caller,frame.initial_stage}};
    const auto observed=::at1::source_ui::observe_extra_source(ram,context,child);
    return observed?KeyboardMenuBinding{observed->object,extra_generation_,observed->scope,observed->phase}:KeyboardMenuBinding{};
}
Coordinator::KeyboardMenuBinding Coordinator::music_binding(std::span<const std::uint8_t> ram,bool require_map) const {
    const auto parent=extra_binding(ram,ExtraChild::music);
    const auto &frame=framework_[2];
    const ::at1::source_ui::MusicSourceContext context{
        music_object_,music_entry_stack_,music_ready_,music_mapped_,music_parent_scope_,framework_depth_,
        {parent.object,parent.scope,parent.phase},
        {frame.object,frame.stack,frame.scope,frame.caller,frame.initial_stage}};
    const auto observed=::at1::source_ui::observe_music_source(ram,context,music_rows_,require_map);
    return observed?KeyboardMenuBinding{observed->object,music_generation_,observed->scope,observed->phase}:KeyboardMenuBinding{};
}
void Coordinator::music_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d6bdc) {
        music_ready_=music_mapped_=false;music_object_=music_entry_stack_=0;music_parent_scope_=0;
        const auto p=extra_binding(ram,ExtraChild::music);
        if(p.object&&framework_depth_==2&&std::uint64_t(sp)+64==p.object&&u32(ram,sp+8)==0x13cd18&&
           c.r[31].w[0]==0x2d435c&&sp>=4768&&!(sp&15)&&range(ram,sp-4768,4768)&&serial(music_generation_)) {
            music_object_=sp-4768;music_entry_stack_=sp;music_parent_scope_=p.scope;
        }
        revoke();
    } else if(pc==0x2d6c40) {
        music_ready_=music_object_&&sp==music_object_&&u32(ram,sp+4752)==0x2d435c&&u32(ram,sp+8)==sp;revoke();
    } else if(pc==0x2d6c54) {
        if(sp==music_object_){music_object_=music_entry_stack_=0;music_parent_scope_=0;music_ready_=music_mapped_=false;revoke();}
    } else if(pc==0x2d6b44) {
        const auto b=music_binding(ram,false);
        // First framework entry and later phase reinitialization have distinct exact returns.
        if(b.object&&c.r[16].w[0]==b.object&&std::uint64_t(sp)+64==b.object&&
           (u32(ram,sp+8)==0x13cca4||u32(ram,sp+8)==0x13ccdc)) {
            music_mapped_=false;revoke();
            const auto observed=::at1::source_ui::observe_music_rows(ram,music_object_);
            if(observed&&serial(music_generation_)) {
                music_rows_=*observed;
                music_mapped_=true;
            }
        }
    }
    if(pc!=0x2d69f0)frame_boundary(ram);
    if(pc==0x2d699c) {
        music_evidence_.clear_candidate();const auto b=music_binding(ram);
        if(owner_==Owner::music_hall&&b.object&&c.r[5].w[0]==b.object&&c.r[31].w[0]==0x13cd50&&std::uint64_t(sp)+48==b.object){music_evidence_.begin(b,sp);}
    } else if(pc==0x2d69f0) {
        const auto b=music_binding(ram);
        if(owner_==Owner::music_hall&&b.object&&music_evidence_.candidate()==b&&c.r[16].w[0]==b.object+1040&&std::uint64_t(sp)+32==music_evidence_.marker()&&u32(ram,sp+16)==0x13cd50){music_evidence_.collect(b,collection_token_);}
        music_evidence_.clear_candidate();
    }
}
Coordinator::ReyvateilBinding Coordinator::reyvateil_binding(std::span<const std::uint8_t> ram) const {
    const auto o=reyvateil_object_;const bool detail=framework_depth_==5,child=framework_depth_==4||detail;const unsigned phase=detail?4u:child?1u:0u;const auto parent=extra_binding(ram,ExtraChild::reyvateil);
    if(!reyvateil_ready_||!o||!parent.object||parent.scope!=reyvateil_parent_scope_||(framework_depth_!=3&&!child)||
       !range(ram,o,7168)||std::uint64_t(o)+7168!=reyvateil_entry_stack_||std::uint64_t(reyvateil_entry_stack_)+64!=parent.object||
       u32(ram,reyvateil_entry_stack_+8)!=0x13cd18||u32(ram,o+7152)!=0x2d430c)return {};
    const auto &f=framework_[2];
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d5a6c||f.initial_stage!=0||u32(ram,o-16)!=0x2d5a6c||
       u16(ram,o)!=phase||u16(ram,o+2)!=phase||u32(ram,o+8)!=o||u32(ram,o+28)!=6||u32(ram,o+1032)!=(detail?3u:child?2u:1u))return {};
    if(child) {
        const auto &nested=framework_[3];
        if(nested.object!=o||std::uint64_t(nested.stack)+80!=o||nested.caller!=0x2d4ee0||nested.initial_stage!=1||!nested.scope||
           u32(ram,o-56)!=0x13cd18||u32(ram,o-96)!=0x2d4ee0||u16(ram,o+834)!=0)return {};
    }
    if(detail) {
        const auto &nested=framework_[4];
        if(nested.object!=o||std::uint64_t(nested.stack)+160!=o||nested.caller!=0x2d50b0||nested.initial_stage!=4||
           !nested.scope||reyvateil_detail_scope_!=nested.scope||u32(ram,o-144)!=0x13cd18||u32(ram,o-176)!=0x2d50b0||u16(ram,o+836)!=1)return {};
    }
    constexpr std::uint32_t cb[]={0x2d47e8,0x2d4920,0,0x2d4928};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+4*i)!=cb[i])return {};
    constexpr std::uint32_t stages[]={0x2d4c8c,0x2d4f18,0x2d5110,0x2d5280,0x2d55bc,0x2d56bc};
    constexpr std::uint32_t updates[]={0x2d4dec,0x2d4fe8,0x2d51dc,0x2d5490,0x2d5668,0x2d58a8};
    for(unsigned i=0;i<6;++i)if(u32(ram,o+32+4*i)!=stages[i]||u32(ram,o+432+4*i)!=updates[i])return {};
    constexpr std::uint32_t actors[]={1,2,7},labels[]={0x9b1cb0,0x9b1cb8,0x9b1d00};
    const auto p=o+1452,level=u32(ram,o+7136);
    const auto root_popup=at1_source_ui::observe_popup(ram,p,{0x417c30,o+3612,{3,1,0x700,0x700,true,true},0,labels});
    if(!root_popup)return {};
    const std::uint32_t selected=root_popup->selection.row;
    if(ram[p+1070]!=(child?0:128)||ram[p+1071]!=128||ram[p+1072]!=0||u32(ram,p+1076)!=0x3f800000)return {};
    // The original updater maps ordinals to fixed actor IDs, unlike its compacting initializer.
    // Admit only the full, source-proven three-row layout; never reinterpret sparse rows.
    if(u32(ram,o+7076)!=selected||level>(selected==2?5u:10u))return {};
    for(unsigned i=0;i<3;++i)if(u32(ram,0x6f2028+4*actors[i])!=labels[i]||!range(ram,labels[i],1))return {};
    unsigned option=0;
    if(child) {
        constexpr std::uint32_t options[]={0xa3ad20,0xa3ad30,0xa3ad40};
        const auto q=o+2532;
        const auto popup=at1_source_ui::observe_popup(ram,q,{0x417c30,o+3636,{3,1,0x700,0x700,true,true},0,options});
        if(!popup)return {};
        option=popup->selection.row;
        if(ram[q+1070]!=(detail?0:128)||ram[q+1071]!=128||ram[q+1072]!=0||ram[q+1073]!=128||ram[q+1074]!=0||u32(ram,q+1076)!=0x3f800000)return {};
        for(unsigned i=0;i<3;++i)if(u32(ram,0xa3ad50+4*i)!=options[i])return {};
    }
    if(detail&&(option!=0||level!=0||u32(ram,o+4372)!=actors[selected]))return {};
    const auto resource=302+selected;
    if(u32(ram,0xc3ee20)!=resource||u32(ram,0xc3ee24)!=resource||!u32(ram,0xc3ee28)||u32(ram,0xc3ee28)>128)return {};
    return {{o,reyvateil_generation_,detail?framework_[4].scope:child?framework_[3].scope:f.scope,parent.phase},selected,level,resource,u32(ram,o+3616),u32(ram,o+3624),u32(ram,o+3632),phase,option};
}
void Coordinator::reyvateil_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d5984) {
        reyvateil_ready_=false;reyvateil_object_=reyvateil_entry_stack_=0;reyvateil_parent_scope_=0;reyvateil_detail_scope_=0;
        const auto p=extra_binding(ram,ExtraChild::reyvateil);
        if(p.object&&framework_depth_==2&&std::uint64_t(sp)+64==p.object&&u32(ram,sp+8)==0x13cd18&&
           c.r[31].w[0]==0x2d430c&&sp>=7168&&!(sp&15)&&range(ram,sp-7168,7168)&&serial(reyvateil_generation_)) {
            reyvateil_object_=sp-7168;reyvateil_entry_stack_=sp;reyvateil_parent_scope_=p.scope;
        }
        revoke();
    } else if(pc==0x2d5a60) {
        reyvateil_ready_=reyvateil_object_&&sp==reyvateil_object_&&u32(ram,sp+7152)==0x2d430c&&u32(ram,sp+8)==sp;revoke();
    } else if(pc==0x2d5a74) {
        if(sp==reyvateil_object_){reyvateil_object_=reyvateil_entry_stack_=0;reyvateil_parent_scope_=0;reyvateil_detail_scope_=0;reyvateil_ready_=false;revoke();}
    }
    if(pc==0x2d5658) {
        reyvateil_detail_scope_=0;
        const auto o=reyvateil_object_;
        if(o&&framework_depth_==5&&c.r[16].w[0]==o+1036&&std::uint64_t(sp)+224==o&&u32(ram,sp+8)==0x13cca4) {
            const auto &f=framework_[4];
            if(f.object==o&&std::uint64_t(f.stack)+160==o&&f.caller==0x2d50b0&&f.initial_stage==4&&u16(ram,o)==4)
                reyvateil_detail_scope_=f.scope;
        }
        revoke();
    } else if(pc==0x2d56ac&&c.r[2].sw[0]==1) {reyvateil_detail_scope_=0;revoke();}
    // Original update has hidden the option popup before any child dispatch.
    if(pc==0x2d5044)revoke();
    if(pc!=0x1345e8 && pc!=0x1348a4 && pc!=0x2d4b60)frame_boundary(ram);
    if(pc==0x2d4928) {
        reyvateil_draw_={};reyvateil_image_entered_=reyvateil_image_complete_=false;
        const auto b=reyvateil_binding(ram);
        if(owner_==Owner::reyvateil&&b.source.object&&c.r[5].w[0]==b.source.object&&c.r[31].w[0]==0x13cd50&&std::uint64_t(sp)+(b.phase==4?208u:b.phase?128u:48u)==b.source.object) {
            reyvateil_draw_=b;reyvateil_draw_frame_=collection_token_;reyvateil_draw_stack_=sp;reyvateil_draw_context_=c.r[4].w[0];
        }
    } else if(pc==0x1345e8) {
        const auto b=reyvateil_binding(ram);
        if(owner_==Owner::reyvateil&&b.source.object&&reyvateil_draw_==b&&reyvateil_draw_frame_==collection_token_&&std::uint64_t(sp)+96==reyvateil_draw_stack_&&
           c.r[31].w[0]==0x134ca0&&c.r[4].w[0]==reyvateil_draw_context_&&u32(ram,sp+16)==0x2d494c&&u32(ram,sp+80)==0x13cd50)
            reyvateil_image_entered_=true;
    } else if(pc==0x1348a4) {
        const auto b=reyvateil_binding(ram);
        if(reyvateil_image_entered_&&owner_==Owner::reyvateil&&b.source.object&&reyvateil_draw_==b&&reyvateil_draw_frame_==collection_token_&&std::uint64_t(sp)+176==reyvateil_draw_stack_&&
           c.r[18].w[0]==reyvateil_draw_context_&&u32(ram,sp+72)==0x134ca0&&u32(ram,sp+96)==0x2d494c&&u32(ram,sp+160)==0x13cd50)
            reyvateil_image_complete_=true;
        reyvateil_image_entered_=false;
    } else if(pc==0x2d4b60) {
        const auto b=reyvateil_binding(ram);
        if(owner_==Owner::reyvateil&&b.source.object&&reyvateil_draw_==b&&reyvateil_draw_frame_==collection_token_&&reyvateil_image_complete_&&
           c.r[17].w[0]==b.source.object&&std::uint64_t(sp)+64==reyvateil_draw_stack_&&u32(ram,sp+48)==0x13cd50) {
            reyvateil_collected_=b;reyvateil_collected_frame_=collection_token_;
        }
        reyvateil_draw_={};reyvateil_image_entered_=reyvateil_image_complete_=false;
    }
}
Coordinator::GrathnodeBinding Coordinator::grathnode_binding(std::span<const std::uint8_t> ram) const {
    const auto o=grathnode_object_;const auto parent=extra_binding(ram,ExtraChild::grathnode);
    if(!grathnode_ready_||!o||!parent.object||parent.scope!=grathnode_parent_scope_||framework_depth_!=3||
       !range(ram,o,27920)||std::uint64_t(o)+27920!=grathnode_entry_stack_||std::uint64_t(grathnode_entry_stack_)+64!=parent.object||
       u32(ram,grathnode_entry_stack_+8)!=0x13cd18||u32(ram,o+27904)!=0x2d432c)return {};
    const auto &f=framework_[2];
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d68cc||f.initial_stage!=0||u32(ram,o-16)!=0x2d68cc||
       u16(ram,o)!=0||u16(ram,o+2)!=0||u32(ram,o+8)!=o||u32(ram,o+28)!=1||u32(ram,o+1032)!=1)return {};
    constexpr std::uint32_t cb[]={0x2d658c,0x2d6620,0,0x2d663c};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+4*i)!=cb[i])return {};
    if(u32(ram,o+32)!=0x2d66b4||u32(ram,o+432)!=0x2d66f0)return {};
    const auto q=o+1036,w=q+4,l=o+2192,g=l+16,category=u16(ram,q+1032),count=u16(ram,l+21550),selected=u16(ram,g+1088);
    if(u32(ram,q)!=2||u32(ram,q+1048)!=0x433770||!(u32(ram,q+1148)&1)||category<4||category>7||u32(ram,o+27888)!=category||
       u16(ram,w+1024)!=1||u16(ram,w+1026)!=8||u16(ram,w+1030)!=0||(u16(ram,w+1036)&256)==0)return {};
    for(unsigned i=0;i<8;++i)if((ram[w+i]&3)!=(i<4?0u:3u))return {};
    if(u16(ram,l+4)!=3||count>566||u32(ram,g)!=0x4207b0||u32(ram,g+12)!=10||u32(ram,g+16)!=4||
       u32(ram,g+20)!=4||u32(ram,g+24)!=count||u32(ram,g+32)!=3||u32(ram,g+36)!=l+2304||
       u16(ram,g+1082)!=count||u16(ram,g+1084)!=1||u16(ram,g+1086)!=0||(u16(ram,g+1094)&256)==0||
       (count?selected>=count:selected!=0))return {};
    const auto id=count?std::uint32_t(std::int32_t(std::int16_t(u16(ram,l+20416+2*selected)))):0xffffffffu;
    if((count&&id>=566)||u32(ram,o+27892)!=id)return {};
    return {{o,grathnode_generation_,f.scope,parent.phase},category,count,selected,id};
}
void Coordinator::grathnode_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d685c) {
        grathnode_ready_=false;grathnode_object_=grathnode_entry_stack_=0;grathnode_parent_scope_=0;
        const auto p=extra_binding(ram,ExtraChild::grathnode);
        if(p.object&&framework_depth_==2&&std::uint64_t(sp)+64==p.object&&u32(ram,sp+8)==0x13cd18&&
           c.r[31].w[0]==0x2d432c&&sp>=27920&&!(sp&15)&&range(ram,sp-27920,27920)&&serial(grathnode_generation_)) {
            grathnode_object_=sp-27920;grathnode_entry_stack_=sp;grathnode_parent_scope_=p.scope;
        }
        revoke();
    } else if(pc==0x2d68c0) {
        grathnode_ready_=grathnode_object_&&sp==grathnode_object_&&u32(ram,sp+27904)==0x2d432c&&u32(ram,sp+8)==sp;revoke();
    } else if(pc==0x2d68d4) {
        if(sp==grathnode_object_){grathnode_object_=grathnode_entry_stack_=0;grathnode_parent_scope_=0;grathnode_ready_=false;revoke();}
    }
    if(pc!=0x2d66a0)frame_boundary(ram);
    if(pc==0x2d663c) {
        grathnode_evidence_.clear_candidate();
        const auto b=grathnode_binding(ram);
        if(owner_==Owner::grathnode&&b.source.object&&c.r[5].w[0]==b.source.object&&c.r[31].w[0]==0x13cd50&&std::uint64_t(sp)+48==b.source.object) {
            grathnode_evidence_.begin(b,{sp,collection_token_});
        }
    } else if(pc==0x2d66a0) {
        const auto b=grathnode_binding(ram);
        if(owner_==Owner::grathnode&&b.source.object&&grathnode_evidence_.candidate()==b&&grathnode_evidence_.marker().token==collection_token_&&
           c.r[16].w[0]==b.source.object+24880&&std::uint64_t(sp)+32==grathnode_evidence_.marker().stack&&u32(ram,sp+16)==0x13cd50) {
            grathnode_evidence_.collect(b,collection_token_);
        }
        grathnode_evidence_.clear_candidate();
    }
}
Coordinator::GalleryBinding Coordinator::gallery_binding(std::span<const std::uint8_t> ram,bool require_map) const {
    const auto o=gallery_object_;const auto parent=extra_binding(ram,ExtraChild::gallery);
    if(!gallery_ready_||!o||!parent.object||parent.scope!=gallery_parent_scope_||framework_depth_!=3||
       !range(ram,o,4160)||std::uint64_t(o)+4160!=gallery_entry_stack_||std::uint64_t(gallery_entry_stack_)+64!=parent.object||
       u32(ram,gallery_entry_stack_+8)!=0x13cd18||u32(ram,o+4144)!=0x2d433c)return {};
    const auto &f=framework_[2];
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d766c||f.initial_stage!=0||u32(ram,o-16)!=0x2d766c||
       u16(ram,o)!=0||u32(ram,o+8)!=o||u32(ram,o+28)!=1||u32(ram,o+1032)!=1)return {};
    constexpr std::uint32_t cb[]={0x2d7128,0x2d7324,0,0x2d7340};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+4*i)!=cb[i])return {};
    if(u32(ram,o+32)!=0x2d73e0||u32(ram,o+432)!=0x2d7424)return {};
    GalleryBinding result{{o,gallery_generation_,f.scope,parent.phase}};
    if(require_map) {
        if(!gallery_mapped_||u16(ram,o+2)!=0||!gallery_map_matches(ram))return {};
        const auto g=o+1040,selected=u32(ram,o+4016);
        if(selected>=gallery_rows_.count||u32(ram,g)!=0x434ca0||u32(ram,g+12)!=10||u32(ram,g+24)!=gallery_rows_.count||
           u32(ram,g+28)!=1||u32(ram,g+36)!=o+3328)return {};
        const auto id=gallery_rows_.entries[selected].resource;
        if(id>32767||!range(ram,0xc3ee20,12)||u32(ram,0xc3ee20)!=id||u32(ram,0xc3ee24)!=id
           ||!u32(ram,0xc3ee28)||u32(ram,0xc3ee28)>128)return {};
        result.selected=selected;result.resource=id;result.overlay_hidden=(u32(ram,0xadea28)&32768)!=0;
    }
    return result;
}
bool Coordinator::gallery_map_matches(std::span<const std::uint8_t> ram) const {
    const auto observed=::at1::source_ui::observe_gallery_rows(ram,gallery_object_);
    return observed && *observed==gallery_rows_;
}
void Coordinator::gallery_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d75f4) {
        gallery_ready_=gallery_mapped_=false;gallery_object_=gallery_entry_stack_=0;gallery_parent_scope_=0;
        const auto p=extra_binding(ram,ExtraChild::gallery);
        if(p.object&&framework_depth_==2&&std::uint64_t(sp)+64==p.object&&u32(ram,sp+8)==0x13cd18&&
           c.r[31].w[0]==0x2d433c&&sp>=4160&&!(sp&15)&&range(ram,sp-4160,4160)&&serial(gallery_generation_)) {
            gallery_object_=sp-4160;gallery_entry_stack_=sp;gallery_parent_scope_=p.scope;
        }
        revoke();
    } else if(pc==0x2d7658) {
        gallery_ready_=gallery_object_&&sp==gallery_object_&&u32(ram,sp+4144)==0x2d433c&&u32(ram,sp+8)==sp;revoke();
    } else if(pc==0x2d7674) {
        if(sp==gallery_object_){gallery_object_=gallery_entry_stack_=0;gallery_parent_scope_=0;gallery_ready_=gallery_mapped_=false;revoke();}
    } else if(pc==0x2d7414) {
        const auto b=gallery_binding(ram,false);
        if(b.source.object&&c.r[16].w[0]==b.source.object+3916&&std::uint64_t(sp)+64==b.source.object&&
           (u32(ram,sp+8)==0x13cca4||u32(ram,sp+8)==0x13ccdc)) {
            gallery_mapped_=false;revoke();
            const auto observed=::at1::source_ui::observe_gallery_rows(ram,gallery_object_);
            if(observed&&serial(gallery_generation_)) {
                gallery_rows_=*observed;
                gallery_mapped_=true;
            }
        }
    }
    if(pc!=0x1345e8 && pc!=0x1348a4 && pc!=0x2d73cc && pc!=0x2d73d0)frame_boundary(ram);
    if(pc==0x2d7340) {
        gallery_evidence_.clear_candidate();gallery_image_entered_=gallery_image_complete_=gallery_overlay_complete_=false;
        const auto b=gallery_binding(ram);
        if(owner_==Owner::gallery&&b.source.object&&c.r[5].w[0]==b.source.object&&c.r[31].w[0]==0x13cd50&&std::uint64_t(sp)+48==b.source.object) {
            gallery_evidence_.begin(b,{sp,collection_token_});gallery_draw_context_=c.r[4].w[0];
        }
    } else if(pc==0x1345e8) {
        const auto b=gallery_binding(ram);
        if(owner_==Owner::gallery&&b.source.object&&gallery_evidence_.candidate()==b&&gallery_evidence_.marker().token==collection_token_&&std::uint64_t(sp)+64==gallery_evidence_.marker().stack&&
           c.r[31].w[0]==0x134ca0&&c.r[4].w[0]==gallery_draw_context_&&u32(ram,sp+16)==0x2d7364&&u32(ram,sp+48)==0x13cd50)
            gallery_image_entered_=true;
    } else if(pc==0x1348a4) {
        const auto b=gallery_binding(ram);
        if(gallery_image_entered_&&owner_==Owner::gallery&&b.source.object&&gallery_evidence_.candidate()==b&&gallery_evidence_.marker().token==collection_token_&&std::uint64_t(sp)+144==gallery_evidence_.marker().stack&&
           c.r[18].w[0]==gallery_draw_context_&&u32(ram,sp+72)==0x134ca0&&u32(ram,sp+96)==0x2d7364&&u32(ram,sp+128)==0x13cd50)
            gallery_image_complete_=true;
        gallery_image_entered_=false;
    } else if(pc==0x2d73cc) {
        const auto b=gallery_binding(ram);
        if(owner_==Owner::gallery&&b.source.object&&gallery_evidence_.candidate()==b&&gallery_evidence_.marker().token==collection_token_&&!b.overlay_hidden&&gallery_image_complete_&&
           c.r[16].w[0]==b.source.object&&std::uint64_t(sp)+32==gallery_evidence_.marker().stack&&u32(ram,sp+16)==0x13cd50)
            gallery_overlay_complete_=true;
    } else if(pc==0x2d73d0) {
        const auto b=gallery_binding(ram);
        if(owner_==Owner::gallery&&b.source.object&&gallery_evidence_.candidate()==b&&gallery_evidence_.marker().token==collection_token_&&gallery_image_complete_&&(b.overlay_hidden||gallery_overlay_complete_)&&
           std::uint64_t(sp)+32==gallery_evidence_.marker().stack&&u32(ram,sp+16)==0x13cd50) {
            gallery_evidence_.collect(b,collection_token_);
        }
        gallery_evidence_.clear_candidate();gallery_image_entered_=gallery_image_complete_=gallery_overlay_complete_=false;
    }
}
Coordinator::KeyboardMenuBinding Coordinator::movie_binding(std::span<const std::uint8_t> ram,bool require_map) const {
    const auto o=movie_session_.object();const auto parent=extra_binding(ram,ExtraChild::movie);
    if(!movie_session_.ready()||!o||!parent.object||parent.scope!=movie_parent_scope_||framework_depth_!=3||
       !range(ram,o,4000)||std::uint64_t(o)+4000!=movie_session_.entry()||std::uint64_t(movie_session_.entry())+64!=parent.object||
       u32(ram,movie_session_.entry()+8)!=0x13cd18||u32(ram,o+3984)!=0x2d434c)return {};
    const auto &f=framework_[2];
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d70a4||f.initial_stage!=0||u32(ram,o-16)!=0x2d70a4||
       u16(ram,o)!=0||u32(ram,o+8)!=o||u32(ram,o+28)!=1||u32(ram,o+1032)!=1)return {};
    constexpr std::uint32_t cb[]={0x2d6cd0,0x2d6d5c,0,0x2d6d64};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+4*i)!=cb[i])return {};
    if(u32(ram,o+32)!=0x2d6dc4||u32(ram,o+432)!=0x2d6f10)return {};
    if(require_map) {
        if(movie_session_.child_pending()||!movie_mapped_||u16(ram,o+2)!=0||!movie_map_matches(ram))return {};
        const auto g=o+1040,w=g+58;
        if(u32(ram,g+28)!=1||u32(ram,g+36)!=o+3328||u32(ram,g)!=0x434ca0||u32(ram,g+12)!=10||u32(ram,g+24)!=movie_rows_.count||u16(ram,w+1024)!=movie_rows_.count||u16(ram,w+1026)!=1||
           u16(ram,w+1028)!=0||u16(ram,w+1030)>=movie_rows_.count||u16(ram,g+1088)>=movie_rows_.count||
           (u16(ram,w+1036)&0x700)!=0x700)return {};
    }
    return {o,movie_generation_,f.scope,parent.phase};
}
bool Coordinator::movie_map_matches(std::span<const std::uint8_t> ram) const {
    const auto observed=::at1::source_ui::observe_movie_rows(ram,movie_session_.object());
    return observed && *observed==movie_rows_;
}
void Coordinator::movie_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d7034) {
        movie_session_.reset();movie_mapped_=false;movie_parent_scope_=0;
        const auto p=extra_binding(ram,ExtraChild::movie);
        if(p.object&&framework_depth_==2&&std::uint64_t(sp)+64==p.object&&u32(ram,sp+8)==0x13cd18&&
           c.r[31].w[0]==0x2d434c&&sp>=4000&&!(sp&15)&&range(ram,sp-4000,4000)&&serial(movie_generation_)) {
            movie_session_.begin(sp-4000,sp);movie_parent_scope_=p.scope;
        }
        revoke();
    } else if(pc==0x2d7098) {
        movie_session_.mark_ready(movie_session_.object()&&sp==movie_session_.object()&&u32(ram,sp+3984)==0x2d434c&&u32(ram,sp+8)==sp);revoke();
    } else if(pc==0x2d70ac) {
        if(sp==movie_session_.object()){movie_session_.reset();movie_parent_scope_=0;movie_mapped_=false;revoke();}
    } else if(pc==0x2d6f00) {
        const auto b=movie_binding(ram,false);
        // First framework entry and later phase reinitialization have distinct exact returns.
        if(b.object&&c.r[16].w[0]==b.object&&std::uint64_t(sp)+64==b.object&&
           (u32(ram,sp+8)==0x13cca4||u32(ram,sp+8)==0x13ccdc)) {
            movie_mapped_=false;revoke();
            const auto observed=::at1::source_ui::observe_movie_rows(ram,movie_session_.object());
            if(observed&&serial(movie_generation_)) {
                movie_rows_=*observed;
                movie_mapped_=true;
            }
        }
    } else if(pc==0x2d6f30||pc==0x2d7018) {
        // Suspend before the native media call, even when it does not enter another framework.
        const auto b=movie_binding(ram,false);
        if(b.object&&c.r[17].w[0]==b.object&&std::uint64_t(sp)+80==b.object&&u32(ram,sp+24)==0x13cd18) {
            if(pc==0x2d6f30&&c.r[2].w[0]==1){movie_session_.suspend_child();revoke();}
            else if(pc==0x2d7018&&movie_session_.child_pending()){movie_session_.resume_child();revoke();}
        }
    }
    if(pc!=0x2d6db0)frame_boundary(ram);
    if(pc==0x2d6d64) {
        movie_evidence_.clear_candidate();const auto b=movie_binding(ram);
        if(owner_==Owner::movie_theater&&b.object&&c.r[5].w[0]==b.object&&c.r[31].w[0]==0x13cd50&&std::uint64_t(sp)+48==b.object){movie_evidence_.begin(b,sp);}
    } else if(pc==0x2d6db0) {
        const auto b=movie_binding(ram);
        if(owner_==Owner::movie_theater&&b.object&&movie_evidence_.candidate()==b&&c.r[16].w[0]==b.object+1040&&std::uint64_t(sp)+32==movie_evidence_.marker()&&u32(ram,sp+16)==0x13cd50){movie_evidence_.collect(b,collection_token_);}
        movie_evidence_.clear_candidate();
    }
}
void Coordinator::capture_extra_popup(const Cpu &c, std::span<const std::uint8_t> ram) {
    const auto binding = extra_evidence_.candidate();
    const auto widget = binding.object + 1452;
    const auto sp = c.r[29].w[0];
    const auto table = u32(ram, widget);
    if (!binding.object || binding != extra_binding(ram) || c.r[16].w[0] != widget ||
        std::uint64_t(sp) + 176 != binding.object || u32(ram, sp + 88) != 0x2d41b4 ||
        c.r[17].w[0] != 7 || ram[widget + 1070] != 128 || u32(ram, widget + 1076) != 0x3f800000) return;
    // 2BEC78 measures the native row template into its stack, then repeats
    // that measurement at widget X, Y+i*pitch. The art ends before the gap.
    const int x = int(u32(ram, widget + 4)), y = int(u32(ram, widget + 8));
    const int width = int(u32(ram, table + 16)), height = int(u32(ram, table + 20));
    const int pitch = int(std::int16_t(u16(ram, sp + 6))) + 1;
    if (u16(ram, sp) || u16(ram, sp + 2) || width <= 0 || width > 640 ||
        height <= 0 || height > 448 || u16(ram, sp + 4) != unsigned(width) ||
        pitch != height + 1 || x < 0 || x > 640 - width || y < 0 || y > 448 - 6*pitch - height) return;
    extra_popup_.binding = binding;
    for (unsigned i = 0; i < extra_popup_.rows.size(); ++i) {
        const int top = y + int(i)*pitch;
        extra_popup_.rows[i] = {x,top,x+width,top+height};
        extra_popup_.flags[i] = ram[widget + 28 + i];
    }
}
void Coordinator::extra_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d438c) {
        extra_session_.reset();extra_parent_scope_=0;
        const auto scope=extra_parent_scope(ram,sp);
        if(scope&&framework_depth_==1&&c.r[31].w[0]==0x2d3d0c&&sp>=2608&&!(sp&15)&&range(ram,sp-2608,2608)) {
            if(!serial(extra_generation_))return;
            extra_session_.begin(sp-2608,sp);extra_parent_scope_=scope;
        }
        revoke();
    } else if(pc==0x2d43e8) {
        extra_session_.mark_ready(extra_session_.object()&&sp==extra_session_.object()&&u32(ram,sp+2592)==0x2d3d0c&&u32(ram,sp+8)==sp);
        revoke();
    } else if(pc==0x2d43fc) {
        if(sp==extra_session_.object()){extra_session_.reset();extra_parent_scope_=cards_extra_scope_=0;music_object_=music_entry_stack_=0;music_parent_scope_=0;music_ready_=music_mapped_=false;movie_session_.reset();movie_parent_scope_=0;movie_mapped_=false;gallery_object_=gallery_entry_stack_=0;gallery_parent_scope_=0;gallery_ready_=gallery_mapped_=false;grathnode_object_=grathnode_entry_stack_=0;grathnode_parent_scope_=0;grathnode_ready_=false;reyvateil_object_=reyvateil_entry_stack_=0;reyvateil_parent_scope_=0;reyvateil_detail_scope_=0;reyvateil_ready_=false;revoke();}
    } else if(pc==0x2d42b4||pc==0x2d4378) {
        if(extra_session_.object()&&c.r[16].w[0]==extra_session_.object()&&std::uint64_t(sp)+64==extra_session_.object()&&u32(ram,sp+8)==0x13cd18) {
            if(pc==0x2d42b4&&c.r[2].w[0]==1){extra_session_.suspend_child();revoke();}
            else if(pc==0x2d4378&&extra_session_.child_pending()){extra_session_.resume_child();revoke();}
        }
    }
    if(pc!=0x2d41b4)frame_boundary(ram);
    if(pc==0x2d4168) {
        extra_popup_={};
        extra_evidence_.clear_candidate();const auto b=extra_binding(ram);
        if(owner_==Owner::title_extra&&b.object&&c.r[5].w[0]==b.object&&c.r[31].w[0]==0x13cd50&&std::uint64_t(sp)+48==b.object){extra_evidence_.begin(b,sp);}
    } else if(pc==0x2d41b4) {
        const auto b=extra_binding(ram);
        if(owner_==Owner::title_extra&&b.object&&extra_evidence_.candidate()==b&&c.r[16].w[0]==b.object+1452&&std::uint64_t(sp)+32==extra_evidence_.marker()&&u32(ram,sp+16)==0x13cd50){extra_evidence_.collect(b,collection_token_);}
        extra_evidence_.clear_candidate();
    }
}
Coordinator::KeyboardMenuBinding Coordinator::save_binding(std::span<const std::uint8_t> ram) const {
    const auto o=save_object_;
    // Slot navigation, or the one source-identified Save overwrite prompt.
    // Other messages, formatting, I/O progress and alternate entry modes stay closed.
    if(!save_ready_ || !save_entry_stack_ || !save_loop_stack_ ||
       (save_title_scope_ ? title_load_scope(ram,save_entry_stack_)!=save_title_scope_ : framework_depth_!=0) ||
       !range(ram,o,63104) || u32(ram,save_global_)!=o ||
       (save_mode_!=2 && save_mode_!=3) || u16(ram,o+63078)!=save_mode_ || u16(ram,o+63090)>=12 ||
       (u32(ram,o+63096)&2) || u32(ram,save_entry_stack_-(save_mode_==2?16:8))!=save_caller_ ||
       u32(ram,save_loop_stack_+24)!=(save_mode_==2?0x30c438u:0x30c548u)) return {};
    const auto phase=u16(ram,o+63076);
    if(phase!=2) {
        const auto w=o+308;
        if(save_mode_!=3 || phase!=10 || u16(ram,o+63080)!=17 ||
           u32(ram,w)!=0x417c30 || u32(ram,w+12)!=2 || u32(ram,w+16)!=1 || u32(ram,w+24)!=o+1388 ||
           u16(ram,w+1052)!=2 || u16(ram,w+1054)!=1 || u16(ram,w+1058)>=2 ||
           !(u16(ram,w+1064)&256) || !ram[w+1070] ||
           u16(ram,o+1388)!=3 || u16(ram,o+1390)!=3 || u32(ram,o+1392)!=0xa80000-26056 ||
           u16(ram,o+1396)!=3 || u16(ram,o+1398)!=3 || u32(ram,o+1400)!=0xa80000-26048) return {};
    }
    // A slot ACK cannot authenticate the overwrite popup, or vice versa.
    return {o,save_generation_,save_loop_stack_,save_mode_|(phase<<8)|(save_title_scope_?0x10000u:0u)};
}
void Coordinator::save_observe(Cpu &c, std::uint32_t pc, std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x30c4e8 || pc==0x30c3e0) {
        const bool load=pc==0x30c3e0;
        save_mode_=load?2:3;save_caller_=0;save_title_scope_=0;
        save_ready_=false;save_object_=save_entry_stack_=save_global_=save_loop_stack_=0;
        const bool ingame=menu_depth_ && c.r[31].w[0]==(load?0x2bf34cu:0x2bf33cu) &&
            std::uint64_t(sp)+32==menus_[menu_depth_-1].stack;
        const auto title=load && c.r[31].w[0]==0x2d3ca4 ? title_load_scope(ram,sp) : 0;
        if((ingame || title) && sp>=(load?64u:48u) && !(sp&15) && c.r[28].w[0]>=20544 &&
           range(ram,c.r[28].w[0]-20544,4)) {
            if(!serial(save_generation_))return;
            save_entry_stack_=sp;save_global_=c.r[28].w[0]-20544;
            save_caller_=c.r[31].w[0];save_title_scope_=title;
        }
        revoke();
    } else if(pc==0x30c0f0) {
        const auto object=u32(ram,save_global_);
        if(save_entry_stack_ && std::uint64_t(sp)+(save_mode_==2?64:48)==save_entry_stack_ &&
           c.r[28].w[0]>=20544 && c.r[28].w[0]-20544==save_global_ &&
           u32(ram,save_entry_stack_-(save_mode_==2?16:8))==save_caller_ &&
           u32(ram,sp+24)==(save_mode_==2?0x30c438u:0x30c548u) &&
           object && !(object&15) && range(ram,object,63104)) {
            save_object_=object;save_loop_stack_=sp;save_ready_=true;
        } else {save_ready_=false;save_object_=save_loop_stack_=0;}
    } else if(pc==0x30c34c && sp==save_loop_stack_) {
        save_ready_=false;revoke();
    } else if(((pc==0x30c578 && save_mode_==3) || (pc==0x30c4d4 && save_mode_==2)) &&
              std::uint64_t(sp)+(save_mode_==2?32:16)==save_entry_stack_) {
        save_ready_=false;save_object_=save_global_=save_entry_stack_=save_loop_stack_=save_caller_=0;save_title_scope_=0;revoke();
    }
    if(pc!=0x30c334)frame_boundary(ram);
    if(pc==0x30c314) {
        save_evidence_.clear_candidate();const auto b=save_binding(ram);
        if(owner_==Owner::save_slots && b.object && sp==save_loop_stack_ &&
           c.r[28].w[0]-20544==save_global_ && c.r[18].w[0]==0xade9c0)save_evidence_.begin(b,0);
    } else if(pc==0x30c334) {
        const auto b=save_binding(ram);
        if(owner_==Owner::save_slots && b.object && save_evidence_.candidate()==b && sp==save_loop_stack_ &&
           c.r[28].w[0]-20544==save_global_ && c.r[18].w[0]==0xade9c0) {
            save_evidence_.collect(b,collection_token_);
        }
        save_evidence_.clear_candidate();
    }
}
void Coordinator::menu_keyboard_observe(Cpu &c, std::uint32_t pc, std::span<const std::uint8_t> ram) {
    if(!enabled_)return;
    using Observer=void (Coordinator::*)(Cpu &,std::uint32_t,std::span<const std::uint8_t>);
    struct Site { std::uint32_t pc, word; Observer observer; };
    // One source entry owns both instruction admission and the native observer.
    // Sorted PCs keep lookup bounded without dynamic registration or allocation.
    static constexpr Site sites[] = {
        {0x1345e8,0x27bdffb0,&Coordinator::menu_window_observe},
        {0x1348a4,0xdfb10008,&Coordinator::menu_window_observe},
        {0x13cc38,0x27bdffd0,&Coordinator::framework_menu_observe},
        {0x13cd68,0x25efffff,&Coordinator::framework_menu_observe},
        {0x2c2784,0x27bdffc0,&Coordinator::framework_menu_observe},
        {0x2c2a5c,0xdfb00000,&Coordinator::framework_menu_observe},
        {0x2c3d34,0x3c0c0001,&Coordinator::framework_menu_observe},
        {0x2c3d98,0x03a0202d,&Coordinator::framework_menu_observe},
        {0x2c3e24,0x3c0c0001,&Coordinator::framework_menu_observe},
        {0x2c6500,0x27bdffe0,&Coordinator::framework_menu_observe},
        {0x2c65ac,0xdfb00000,&Coordinator::framework_menu_observe},
        {0x2c6c6c,0x27bd8040,&Coordinator::framework_menu_observe},
        {0x2c6cbc,0x03a0202d,&Coordinator::framework_menu_observe},
        {0x2c6d48,0xdfbf7fb0,&Coordinator::framework_menu_observe},
        {0x2c82d8,0x27bdffe0,&Coordinator::framework_menu_observe},
        {0x2c8380,0xdfb00000,&Coordinator::framework_menu_observe},
        {0x2c8aa0,0x3c0c0001,&Coordinator::framework_menu_observe},
        {0x2c8b00,0x03a0202d,&Coordinator::framework_menu_observe},
        {0x2c8b74,0x3c0c0001,&Coordinator::framework_menu_observe},
        {0x2ca7ec,0x27bdffe0,&Coordinator::framework_menu_observe},
        {0x2ca870,0xdfb00000,&Coordinator::framework_menu_observe},
        {0x2cad84,0x0200202d,&Coordinator::framework_menu_observe},
        {0x2cada8,0x27bdc360,&Coordinator::framework_menu_observe},
        {0x2cadc0,0xdfbf3c90,&Coordinator::framework_menu_observe},
        {0x2ccc08,0x27bdffe0,&Coordinator::framework_menu_observe},
        {0x2ccdfc,0xdfb00000,&Coordinator::framework_menu_observe},
        {0x2cd268,0x27bdfff0,&Coordinator::framework_menu_observe},
        {0x2cd280,0x0040802d,&Coordinator::framework_menu_observe},
        {0x2cd2fc,0x0200202d,&Coordinator::framework_menu_observe},
        {0x2cd308,0x0c0400f0,&Coordinator::framework_menu_observe},
        {0x2d3504,0x27bdffe0,&Coordinator::title_observe},
        {0x2d358c,0x8e0f0970,&Coordinator::title_observe},
        {0x2d3c18,0x240f0001,&Coordinator::title_observe},
        {0x2d3d9c,0xdfb00000,&Coordinator::title_observe},
        {0x2d3db0,0x27bdf660,&Coordinator::title_observe},
        {0x2d3e54,0x3a0202d,&Coordinator::title_observe},
        {0x2d3e60,0xc04f36e,&Coordinator::title_observe},
        {0x2d4168,0x27bdffe0,&Coordinator::extra_observe},
        {0x2d41b4,0xdfb00000,&Coordinator::extra_observe},
        {0x2d42b4,0x240f0002,&Coordinator::extra_observe},
        {0x2d4378,0x1c0102d,&Coordinator::extra_observe},
        {0x2d438c,0x27bdf5d0,&Coordinator::extra_observe},
        {0x2d43e8,0x3a0202d,&Coordinator::extra_observe},
        {0x2d43fc,0xdfbf0a20,&Coordinator::extra_observe},
        {0x2d4928,0x27bdffc0,&Coordinator::reyvateil_observe},
        {0x2d4b60,0xdfb00010,&Coordinator::reyvateil_observe},
        {0x2d5044,0x862e0e06,&Coordinator::reyvateil_observe},
        {0x2d5658,0xdfb00000,&Coordinator::reyvateil_observe},
        {0x2d56ac,0xdfb00000,&Coordinator::reyvateil_observe},
        {0x2d5984,0x27bde400,&Coordinator::reyvateil_observe},
        {0x2d5a60,0x3a0202d,&Coordinator::reyvateil_observe},
        {0x2d5a74,0xdfbf1bf0,&Coordinator::reyvateil_observe},
        {0x2d663c,0x27bdffe0,&Coordinator::grathnode_observe},
        {0x2d66a0,0xdfb00000,&Coordinator::grathnode_observe},
        {0x2d685c,0x27bd92f0,&Coordinator::grathnode_observe},
        {0x2d68c0,0x3a0202d,&Coordinator::grathnode_observe},
        {0x2d68d4,0xdfbf6d00,&Coordinator::grathnode_observe},
        {0x2d699c,0x27bdffe0,&Coordinator::music_observe},
        {0x2d69f0,0xdfb00000,&Coordinator::music_observe},
        {0x2d6b44,0xdfb00000,&Coordinator::music_observe},
        {0x2d6bdc,0x27bded60,&Coordinator::music_observe},
        {0x2d6c40,0x3a0202d,&Coordinator::music_observe},
        {0x2d6c54,0xdfbf1290,&Coordinator::music_observe},
        {0x2d6d64,0x27bdffe0,&Coordinator::movie_observe},
        {0x2d6db0,0xdfb00000,&Coordinator::movie_observe},
        {0x2d6f00,0xdfb00000,&Coordinator::movie_observe},
        {0x2d6f30,0x240f0002,&Coordinator::movie_observe},
        {0x2d7018,0x1c0102d,&Coordinator::movie_observe},
        {0x2d7034,0x27bdf060,&Coordinator::movie_observe},
        {0x2d7098,0x3a0202d,&Coordinator::movie_observe},
        {0x2d70ac,0xdfbf0f90,&Coordinator::movie_observe},
        {0x2d7340,0x27bdffe0,&Coordinator::gallery_observe},
        {0x2d73cc,0xdfb00000,&Coordinator::gallery_observe},
        {0x2d73d0,0xdfb10008,&Coordinator::gallery_observe},
        {0x2d7414,0xdfb00000,&Coordinator::gallery_observe},
        {0x2d75f4,0x27bdefc0,&Coordinator::gallery_observe},
        {0x2d7658,0x8faf102c,&Coordinator::gallery_observe},
        {0x2d7674,0xdfbf1030,&Coordinator::gallery_observe},
        {0x2dbba8,0x27bdffe0,&Coordinator::framework_menu_observe},
        {0x2dbd68,0xdfb10008,&Coordinator::framework_menu_observe},
        {0x2dd488,0x3c0c0001,&Coordinator::framework_menu_observe},
        {0x2dd4f8,0x0c06616a,&Coordinator::framework_menu_observe},
        {0x2dd6c0,0x3c0c0001,&Coordinator::framework_menu_observe},
        {0x30c0f0,0x8f8fafc0,&Coordinator::save_observe},
        {0x30c314,0x0c0c2fec,&Coordinator::save_observe},
        {0x30c334,0x0c041ad4,&Coordinator::save_observe},
        {0x30c34c,0x0c042162,&Coordinator::save_observe},
        {0x30c3e0,0x27bdffe0,&Coordinator::save_observe},
        {0x30c4d4,0xdfb00000,&Coordinator::save_observe},
        {0x30c4e8,0x27bdfff0,&Coordinator::save_observe},
        {0x30c578,0xdfb00000,&Coordinator::save_observe},
        {0x30dafc,0x27bdffe0,&Coordinator::framework_menu_observe},
        {0x30dc90,0xdfb00000,&Coordinator::framework_menu_observe},
        {0x310588,0x3c0c0001,&Coordinator::framework_menu_observe},
        {0x3105ec,0x3c0f0001,&Coordinator::framework_menu_observe},
        {0x310604,0x3c0c0001,&Coordinator::framework_menu_observe},
        {0x310a8c,0x27bdffe0,&Coordinator::framework_menu_observe},
        {0x310bb0,0xdfb00000,&Coordinator::framework_menu_observe},
        {0x312400,0x3c0c0002,&Coordinator::framework_menu_observe},
        {0x31246c,0x03a0202d,&Coordinator::framework_menu_observe},
        {0x312480,0x3c0c0002,&Coordinator::framework_menu_observe},
    };
    // Every initializer names an explicit member function. GCC's ASan
    // instrumentation does not permit comparing those member pointers with
    // null during constant evaluation; validate the scalar table here.
    static_assert([] {
        for(std::size_t i=0;i<std::size(sites);++i)
            if(!sites[i].word || (i && sites[i-1].pc>=sites[i].pc)) return false;
        return true;
    }(), "menu keyboard sites must be unique, sorted and complete");
    const auto site=std::lower_bound(std::begin(sites),std::end(sites),pc,
        [](const Site &s,std::uint32_t key){return s.pc<key;});
    if(site==std::end(sites) || site->pc!=pc || !site->observer || u32(ram,pc)!=site->word){cancel();return;}
    (this->*site->observer)(c,pc,ram);
}
void Coordinator::menu_window_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    // These shared window hooks can only complete a candidate started by
    // the owner's outer draw hook.
    if(owner_==Owner::reyvateil && reyvateil_draw_.source.object)reyvateil_observe(c,pc,ram);
    else if(owner_==Owner::gallery && gallery_evidence_.candidate().source.object)gallery_observe(c,pc,ram);
}
void Coordinator::framework_menu_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2c6c6c) {
        equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;keyboard_menu_owner_=Owner::cards;cards_extra_scope_=0;
        const auto parent=extra_binding(ram,ExtraChild::cards);
        const bool extra=parent.object&&framework_depth_==2&&c.r[4].w[0]==1&&c.r[31].w[0]==0x2c6d80&&
            std::uint64_t(sp)+80==parent.object&&u32(ram,sp)==0x2d42fc&&u32(ram,sp+24)==0x13cd18;
        const bool ingame=menu_depth_&&!framework_depth_&&c.r[4].w[0]==0&&c.r[31].w[0]==0x2c6d64&&
            std::uint64_t(sp)+48==menus_[menu_depth_-1].stack&&u32(ram,sp)==0x2bf3d4;
        if((extra||ingame)&&sp>=32704&&!(sp&15)&&range(ram,sp-32704,32704)) {
            if(!serial(equipment_generation_))return;
            equipment_entry_stack_=sp;equipment_object_=sp-32704;cards_extra_scope_=extra?parent.scope:0;
        }
        revoke();
    } else if(pc==0x2c6cbc) {
        const bool extra=cards_extra_scope_!=0;
        equipment_ready_=keyboard_menu_owner_==Owner::cards&&equipment_object_&&sp==equipment_object_&&
            u32(ram,sp+8)==sp&&u32(ram,sp+24)==0x2c6500&&u32(ram,sp+32672)==(extra?1u:0u)&&
            u32(ram,equipment_entry_stack_-16)==(extra?0x2c6d80u:0x2c6d64u)&&u32(ram,equipment_entry_stack_)==(extra?0x2d42fcu:0x2bf3d4u);
    } else if(pc==0x2dd488) {
        equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;keyboard_menu_owner_=Owner::shop;
        const auto parent=c.r[16].w[0], stage=u16(ram,parent);
        if(framework_depth_ && c.r[31].w[0]==0x2e4bfc && sp>=73584 && !(sp&15) &&
           framework_[framework_depth_-1].object==parent && std::uint64_t(sp)+64==framework_[framework_depth_-1].stack &&
           range(ram,parent,2290) && stage<100 && u32(ram,parent+432+stage*4)==0x2e4bd4 &&
           u32(ram,sp+8)==0x13cd18 && u32(ram,0x2e4bd4)==0x27bdfff0 && u32(ram,0x2e4bf4)==0x0c0b7522 &&
           std::uint16_t(c.r[4].w[0])==u16(ram,parent+2288) && range(ram,sp-73584,73584)) {
            if(!serial(equipment_generation_))return;
            equipment_entry_stack_=sp;equipment_object_=sp-73584;shop_id_=std::uint16_t(c.r[4].w[0]);
        }
        revoke();
    } else if(pc==0x2dd4f8) {
        equipment_ready_=keyboard_menu_owner_==Owner::shop && equipment_object_ && sp==equipment_object_ &&
            u32(ram,sp+8)==sp && u32(ram,sp+24)==0x2dbba8 && u32(ram,equipment_entry_stack_-8)==0x2e4bfc;
    } else if(pc==0x312400) {
        keyboard_menu_owner_=Owner::install;equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;
        if(menu_depth_ && sp>=171248 && !(sp&15) && c.r[31].w[0]==0x2bf468 &&
           std::uint64_t(sp)+32==menus_[menu_depth_-1].stack && range(ram,sp-171248,171248)) {
            if(!serial(equipment_generation_))return;
            equipment_entry_stack_=sp;equipment_object_=sp-171248;
        }
    } else if(pc==0x31246c) {
        const auto o=equipment_object_;
        equipment_ready_=keyboard_menu_owner_==Owner::install && o && sp==o && u32(ram,o+8)==o &&
            u32(ram,o+24)==0x310a8c && u32(ram,equipment_entry_stack_-16)==0x2bf468 && !(u32(ram,o+171224)&512);
    } else if(pc==0x2cd268) {
        keyboard_menu_owner_=Owner::help;equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;
        if(menu_depth_ && sp>=16 && !(sp&15) && c.r[31].w[0]==0x2bf404 &&
           std::uint64_t(sp)+32==menus_[menu_depth_-1].stack) equipment_entry_stack_=sp;
        revoke();
    } else if(pc==0x2cd280) {
        const auto o=c.r[2].w[0];
        if(keyboard_menu_owner_==Owner::help && equipment_entry_stack_ && std::uint64_t(sp)+16==equipment_entry_stack_ &&
           c.r[31].w[0]==0x2cd280 && u32(ram,sp+8)==0x2bf404 && o && !(o&15) && range(ram,o,9840)) {
            if(!serial(equipment_generation_))return;
            equipment_object_=o;
        } else {equipment_object_=equipment_entry_stack_=0;equipment_ready_=false;}
    } else if(pc==0x2cd2fc) {
        const auto o=equipment_object_;
        equipment_ready_=keyboard_menu_owner_==Owner::help && o && std::uint64_t(sp)+16==equipment_entry_stack_ &&
            c.r[16].w[0]==o && u32(ram,sp+8)==0x2bf404 && u32(ram,o+8)==o && u32(ram,o+24)==0x2ccc08;
    } else if(pc==0x2cd308) {
        if(keyboard_menu_owner_==Owner::help && std::uint64_t(sp)+16==equipment_entry_stack_ && c.r[16].w[0]==equipment_object_) {
            equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;revoke();
        }
    } else if(pc==0x2cada8) {
        keyboard_menu_owner_=Owner::song_magic;equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;
        if(menu_depth_ && sp>=15520 && !(sp&15) && c.r[31].w[0]==0x2bf3b4 &&
           std::uint64_t(sp)+32==menus_[menu_depth_-1].stack && range(ram,sp-15520,15520)) {
            if(!serial(equipment_generation_))return;
            equipment_entry_stack_=sp;equipment_object_=sp-15520;
        }
    } else if(pc==0x2cad84) {
        const auto o=equipment_object_;
        equipment_ready_=keyboard_menu_owner_==Owner::song_magic && o && std::uint64_t(sp)+16==o &&
            c.r[16].w[0]==o && u32(ram,o+8)==o && u32(ram,o+24)==0x2ca7ec &&
            u32(ram,equipment_entry_stack_-16)==0x2bf3b4 && u32(ram,o-8)==0x2cadc0 && u32(ram,o+15488)==0xffffffffu;
    } else if(pc==0x310588 || pc==0x2c3d34 || pc==0x2c8aa0) {
        const bool status=pc==0x2c3d34, formation=pc==0x2c8aa0;
        keyboard_menu_owner_=formation?Owner::formation:status?Owner::status:Owner::equipment;
        const unsigned size=native_menu_spec(keyboard_menu_owner_)->object_bytes;
        const unsigned caller=formation?0x2bf3e4:status?0x2bf3c4:0x2bf3a4;
        equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;
        // Only actual Equipment ID6, Formation ID7 or Status ID8 dispatch from the native main menu.
        // A source draw, reused address or other call site cannot create it.
        if(menu_depth_ && sp>=size && !(sp&15) && c.r[31].w[0]==caller &&
           std::uint64_t(sp)+32==menus_[menu_depth_-1].stack && range(ram,sp-size,size)) {
            if(!serial(equipment_generation_))return;
            equipment_entry_stack_=sp;equipment_object_=sp-size;
        }
    } else if(pc==0x3105ec || pc==0x2c3d98 || pc==0x2c8b00) {
        const bool status=pc==0x2c3d98, formation=pc==0x2c8b00;
        if(keyboard_menu_owner_==(formation?Owner::formation:status?Owner::status:Owner::equipment) && equipment_object_ && sp==equipment_object_ &&
           u32(ram,sp+8)==sp && u32(ram,sp+24)==(formation?0x2c82d8u:status?0x2c2784u:0x30dafcu) &&
           u32(ram,equipment_entry_stack_-16)==(formation?0x2bf3e4u:status?0x2bf3c4u:0x2bf3a4u)) equipment_ready_=true;
        else {equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;}
    } else if(pc==0x310604 || pc==0x2c3e24 || pc==0x2dd6c0 || pc==0x2c6d48 || pc==0x2c8b74 || pc==0x2cadc0 || pc==0x312480) {
        if(sp==equipment_object_){equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;}
    } else if(pc==0x13cc38) {
        // Observe ALL native framework frames. Unknown nested modals block the
        // equipment owner rather than inheriting its keyboard authorization.
        const auto object=c.r[4].w[0];
        if(framework_depth_==framework_.size() || (sp&15) || sp<48 ||
           !range(ram,sp-48,48) || !range(ram,object,1036) ||
           (framework_depth_ && sp>=framework_[framework_depth_-1].stack)) {cancel();return;}
        if(!serial(framework_serial_))return;
        framework_[framework_depth_++]={object,sp,framework_serial_,c.r[31].w[0],c.r[5].w[0]};
        revoke();
    } else if(pc==0x13cd68) {
        if(framework_depth_) {
            const auto &top=framework_[framework_depth_-1];
            if(top.object!=c.r[16].w[0] || std::uint64_t(sp)+48!=top.stack){cancel();return;}
            framework_[--framework_depth_]={};revoke();
        }
    }
    const auto *draw=::at1::source_ui::native_menu_draw_spec(pc);
    if(!draw || pc==draw->callbacks[3])frame_boundary(ram);
    if(!draw)return;
    const auto binding=owner_==draw->owner ? keyboard_menu_binding(ram) : KeyboardMenuBinding{};
    if(pc==draw->callbacks[3]) {
        equipment_draw_scope_=0;equipment_draw_binding_={};
        if(keyboard_menu_owner_==draw->owner && owner_==keyboard_menu_owner_ && binding.object && c.r[5].w[0]==binding.object &&
           c.r[31].w[0]==0x13cd50 && std::uint64_t(sp)+48==framework_[framework_depth_-1].stack) {
            equipment_draw_scope_=binding.scope;equipment_draw_binding_=binding;equipment_draw_stack_=sp;
        }
    } else {
        const auto &completion=draw->draw;
        const auto reference=completion.fixed_reference ? completion.fixed_reference : binding.object;
        if(keyboard_menu_owner_==draw->owner && owner_==keyboard_menu_owner_ && binding.object && equipment_draw_binding_==binding && equipment_draw_scope_==binding.scope &&
           c.r[completion.reference_register].w[0]==reference && std::uint64_t(sp)+completion.stack_bytes==equipment_draw_stack_ &&
           u32(ram,sp+completion.saved_return)==0x13cd50) {
            equipment_collected_=binding;equipment_collected_frame_=collection_token_;
        }
        equipment_draw_scope_=0;equipment_draw_binding_={};
    }
}
void Coordinator::refresh(std::span<const std::uint8_t> ram, bool start_collection) {
    if (!enabled_)return;
    const auto env=transport_.environment();
    // Losing the host publication also retires a click already taken from
    // the queue but not yet read by the original game selector.
    set_environment(env.published && env.focused,env.published && env.widescreen,
                    env.published ? env.viewport_revision : 0);
    const auto frame=ps2::frame_count();

    if (!environment_.available() || !clock_ok(frame)) { handoff(Owner::none); return; }
    if (frame!=frame_) {
        if (frame<frame_) { cancel(); return; }
        frame_=frame;
    }
    if (start_collection && collection_token_!=frame+1) {
        collection_token_=frame+1; shop_confirm_collected_valid_=false;quantity_collected_valid_=false;shop_collected_valid_=false;item_target_collected_valid_=item_confirm_collected_valid_=item_tabs_collected_valid_=items_collected_valid_=collected_valid_=choice_collected_valid_=recipe_collected_valid_=battle_collected_valid_=false;
        dialogue_.begin_frame(collection_token_);
        save_evidence_.clear_collected();equipment_collected_={};equipment_collected_frame_=0;title_evidence_.clear_collected();extra_evidence_.clear_collected();music_evidence_.clear_collected();movie_evidence_.clear_collected();gallery_evidence_.clear_collected();grathnode_evidence_.clear_collected();reyvateil_collected_={};reyvateil_collected_frame_=0;
    }
    Owner next=Owner::none;
    std::uint32_t slot=0; std::uint64_t generation=0;
    const auto items=items_.binding();
    if (!(items==items_identity_)) {
        revoke(); serial(epoch_); items_identity_=items;
    }
    const auto recipe=recipe_.binding();
    if (!(recipe==recipe_identity_)) {
        revoke(); serial(epoch_); recipe_identity_=recipe;
    }
    const auto battle_owner=u32(ram,0x863dd0);
    const bool in_battle=range(ram,battle_owner,0x1b2ba0) && !(battle_owner&15);
    const auto b=battle_identity_;
    if (b.owner && (!in_battle || battle_owner!=b.owner ||
        (b.active && (!range(ram,b.actor,35904) || !ram[b.actor+35817] ||
         u32(ram,b.actor+32)!=0 || u32(ram,b.actor+36)!=battle_turn_ ||
         std::uint32_t(at1_battle_initiative::encounter.acting(b.owner))!=battle_turn_)))) {
        revoke(); serial(epoch_); battle_identity_={}; battle_setup_sp_=battle_setup_owner_=0;
    }
    KeyboardMenuBinding title{},extra{},music{},movie{},save{},equipment{};
    GalleryBinding gallery{};
    GrathnodeBinding grathnode{};
    ReyvateilBinding reyvateil{};
    const bool equipment_ready=equipment_object_ && equipment_ready_;
    const bool blocks_parent=(keyboard_menu_owner_==Owner::help && equipment_entry_stack_) ||
        ((keyboard_menu_owner_==Owner::shop || keyboard_menu_owner_==Owner::cards ||
          keyboard_menu_owner_==Owner::formation || keyboard_menu_owner_==Owner::song_magic ||
          keyboard_menu_owner_==Owner::help || keyboard_menu_owner_==Owner::install) && equipment_object_);
    at1_pointer::Binding choice{};
    if (at1_system_menu::pointer_live()) next=Owner::pc_page;
    else if(items.active) {
        // An allocated Items frame blocks its hidden parent even during a
        // category transition or nested target dialog. Only proven main phase
        // can collect pointer geometry; other phases fail closed.
        const auto target=item_target_.binding();
        if(target.generation && target.parent==items) {
            if(at1_items_target::active(ram,target))next=Owner::items_target;
            // Allocated target and nested error phases block the hidden parent.
        } else if(at1_items_confirmation::active(ram,items))next=Owner::items_confirmation;
        else if(items_.active(ram)||at1_items_categories::active(ram,items)) next=Owner::items;
    }
    else if(save_entry_stack_) {
        // A hidden parent must not inherit keys during Save prompts/progress.
        if(save_ready_ && (save=save_binding(ram)).object)next=Owner::save_slots;
    }
    else if(extra_session_.object()) {
        if(cards_extra_scope_ && keyboard_menu_owner_==Owner::cards && equipment_ready &&
           (equipment=keyboard_menu_binding(ram)).object)next=Owner::cards;
        else if(music_ready_ && (music=music_binding(ram)).object)next=Owner::music_hall;
        else if(movie_session_.ready() && (movie=movie_binding(ram)).object)next=Owner::movie_theater;
        else if(gallery_ready_ && (gallery=gallery_binding(ram)).source.object)next=Owner::gallery;
        else if(grathnode_ready_ && (grathnode=grathnode_binding(ram)).source.object)next=Owner::grathnode;
        else if(reyvateil_ready_ && (reyvateil=reyvateil_binding(ram)).source.object)next=Owner::reyvateil;
        else if(extra_session_.ready() && (extra=extra_binding(ram)).object)next=Owner::title_extra;
    }
    else if(title_session_.object()) {
        if(title_session_.ready() && (title=title_binding(ram)).object)next=Owner::title;
    }
    else if (equipment_ready && (equipment=keyboard_menu_binding(ram)).object) next=keyboard_menu_owner_;
    else if (blocks_parent) {
        // A pending constructor or unsupported child phase keeps the parent hidden.
    }
    else if (recipe.active) next=Owner::recipe;
    else if (menu_depth_) {
        if (main_menu_binding().active) next=Owner::main_menu;
        // Native dispatcher/recursion/open/close blocks lower surfaces, including
        // unsupported recipes. A hidden parent menu is never an input owner.
    } else if (in_battle) {
        // A real stage4/6 setup may publish. Unknown/retired battle stages
        // block story/EVD instead of falling through to a background surface.
        if (battle_identity_.active && (battle_identity_.stage==at1_battle_pointer::Stage::command ||
            battle_identity_.stage==at1_battle_pointer::Stage::target))
            next=Owner::battle;
    } else {
        choice=choice_.binding();
        if (choice.generation && choice.group>=0 && range(ram,choice.descriptor,1111) &&
            ram[choice.descriptor+1110]==1) next=Owner::choice;
        else {
            constexpr auto b=at1_dialogue_pointer::base;
            const auto index=u16(ram,b+2400);
            if (index<5 && range(ram,b,2420) && u16(ram,b+2402)==0 &&
                ram[b+2410]==1 && ram[b+2415]==0) {
                slot=b+index*at1_dialogue_pointer::stride;
                generation=dialogue_.native_generation(slot);
                if (generation && u16(ram,slot)!=0xffff && ram[slot+18]==0 &&
                    ram[slot+19]==0 && u16(ram,slot+28)==100) next=Owner::dialogue;
            }
        }
    }
    if(next==Owner::none && field_unblocked(ram) && field_.eligible(ram,collection_token_))next=Owner::field;
    handoff(next);
    if(next==Owner::none&&environment_.wide_layout())return;
    const auto shop=shop_live_binding(equipment);
    if(shop!=shop_identity_) {revoke();serial(epoch_);shop_identity_=shop;}
    shop_.bind(shop);
    if(next==Owner::music_hall && music_navigation_.generation) {
        if(music_navigation_==music && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        else {music_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::grathnode && grathnode_navigation_.source.generation) {
        if(grathnode_navigation_==grathnode && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        else {grathnode_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::reyvateil && reyvateil_navigation_.source.generation) {
        if(reyvateil_navigation_==reyvateil && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        else {reyvateil_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::gallery && gallery_navigation_.source.generation) {
        if(gallery_navigation_==gallery && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        else {gallery_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::movie_theater && movie_navigation_.generation) {
        if(movie_navigation_==movie && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        else {movie_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::title_extra && extra_navigation_.generation) {
        if(extra_navigation_==extra && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        else {extra_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::title && title_navigation_.generation) {
        if(title_navigation_!=title) {
            title_navigation_={};desktop_input::keyboard_navigation().revoke();
            transport_.clear();visible_geometry_.reset();
        } else if(desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
    }
    if(next==Owner::save_slots && save_navigation_.generation) {
        if(save_navigation_==save && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        else {save_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::main_menu && main_navigation_.generation) {
        if(main_navigation_==main_menu_binding() && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        else {main_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::choice && choice_navigation_.generation) {
        if(choice_navigation_==choice && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        else {choice_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if((next==Owner::items||next==Owner::items_confirmation||next==Owner::items_target) && items_navigation_.generation) {
        if(items_navigation_==items && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        else {items_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::recipe && recipe_navigation_.generation) {
        if(recipe_navigation_==recipe && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        else {recipe_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::battle && battle_navigation_.generation) {
        if(battle_navigation_==battle_identity_ && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        else {battle_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if((native_menu_spec(next)!=nullptr) && equipment_navigation_.generation) {
        if(equipment_navigation_==equipment && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        else {equipment_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if (next==Owner::dialogue) {
        if (slot!=dialogue_slot_ || generation!=dialogue_generation_) {
            revoke(); serial(epoch_);
            dialogue_slot_=slot; dialogue_generation_=generation;
        }
        const auto x_scale=environment_.wide_layout() ? ::at1::camera::active_x_scale() : ::at1::camera::classic_x_scale;
        dialogue_.set_context({slot,generation,epoch_,environment_.revision(),true,x_scale});
    } else dialogue_.set_context({});
    const bool geometry=next==Owner::title || next==Owner::title_extra || next==Owner::shop || next==Owner::choice || next==Owner::main_menu ||
        next==Owner::items || next==Owner::items_confirmation || next==Owner::items_target ||
        next==Owner::recipe || next==Owner::dialogue;
    if (geometry) ::at1::presented_geometry::begin({collection_token_,epoch_,environment_.revision(),0,std::uint32_t(next)},
        ::at1::hud_source::epoch.load(std::memory_order_acquire));
    else ::at1::presented_geometry::cancel();
}
void Coordinator::publish_surface(desktop_input::Surface surface) {
    switch (owner_) {
    case Owner::main_menu:
    case Owner::choice:
    case Owner::items:
    case Owner::items_confirmation:
    case Owner::recipe:
    case Owner::battle:
        surface.can_hover = true;
        break;
    case Owner::items_target:
        surface.can_hover = item_target_presented_.phase == 0;
        break;
    case Owner::shop:
        surface.can_hover = shop_presented_valid_ || shop_confirm_presented_valid_;
        break;
    default:
        break;
    }
    const bool current=visible_geometry_ && visible_geometry_->identity.source==surface.frame &&
        visible_geometry_->identity.epoch==epoch_ && visible_geometry_->identity.owner==std::uint32_t(owner_);
    transport_.publish(surface,current?visible_geometry_:desktop_input::GeometryReceipt{});
}
bool Coordinator::recover_system(std::uint64_t source,bool viewport_matches) {
    if (owner_!=Owner::pc_page || !viewport_matches) return false;
    at1_system_menu::PointerSnapshot pc;
    const auto through=at1_system_menu::recover_pointer_source(source,transport_.displayed_source(),environment_.revision(),pc);
    if (!through) return false;
    present_system(pc,true,through);
    return true;
}
void Coordinator::present_system(const at1_system_menu::PointerSnapshot &pc,bool viewport_matches,std::uint64_t equivalent_through) {
    if(pc_presented_generation_!=pc.generation) {
        if(!serial(menu_surface_))return;
    }
    if(!at1_system_menu::pointer_present(pc,menu_surface_,equivalent_through)){revoke_presented();return;}
    pc_presented_generation_=pc.generation;
    if (!viewport_matches) { at1_system_menu::pointer_revoke();transport_.clear();return; }
    desktop_input::Surface surface{desktop_input::SurfaceKind::menu,menu_surface_,pc.frame,false,!pc.root,
        !pc.root || std::any_of(pc.original.begin(),pc.original.end(),[](const auto &t){return t.shown;})};
    surface.can_hover=true;
    surface.equivalent_through=static_cast<std::uint32_t>(std::min<std::uint64_t>(equivalent_through,UINT32_MAX));
    if(pc.root)for(unsigned i=0;i<2;++i)if(pc.original[18+i].shown) {
        const auto &r=pc.original[18+i].bounds64;
        surface.drag_owner=epoch_;
        surface.drag_regions[i]={4+i,::at1::ui_coordinates::source::normalized_bounds(r,64)};
    }
    publish_surface(surface);
}
bool Coordinator::image_fresh(std::uint64_t source) const {
    if(frame_<source)return false;
    if(visible_geometry_)return visible_geometry_->identity.source==source &&
        visible_geometry_->identity.epoch==epoch_ && visible_geometry_->identity.owner==std::uint32_t(owner_) &&
        transport_.image_current(visible_geometry_);
    const auto age=frame_-source;
    return age<=2 || age-2<=transport_.source_history_ticks(source);
}
bool Coordinator::same_geometry_actions(const MenuActions &a,const MenuActions &b) {
    if (a.epoch!=b.epoch || a.owner!=b.owner || a.viewport_matches!=b.viewport_matches) return false;
    return std::visit([&](const auto &left) {
        using T = std::decay_t<decltype(left)>;
        const auto &right = std::get<T>(b.data);
        if constexpr (std::is_same_v<T, ShopActions>) {
            return left.shop_valid==right.shop_valid && left.quantity_valid==right.quantity_valid &&
                left.shop_confirmation_valid==right.shop_confirmation_valid &&
                (!left.shop_valid || at1_shop_pointer::same_surface(left.shop,right.shop)) &&
                (!left.quantity_valid || at1_shop_pointer::same_quantity(left.quantity,right.quantity)) &&
                (!left.shop_confirmation_valid || at1_shop_pointer::same_confirmation(left.shop_confirmation,right.shop_confirmation));
        } else if constexpr (std::is_same_v<T, ItemsActions>) {
            return left.items_list_valid==right.items_list_valid && left.items_empty_valid==right.items_empty_valid &&
                left.items_tabs_valid==right.items_tabs_valid &&
                (!(left.items_list_valid||left.items_empty_valid) || at1_items_pointer::same_surface(left.items,right.items)) &&
                (!left.items_tabs_valid || at1_items_categories::same_surface(left.item_tabs,right.item_tabs));
        } else if constexpr (std::is_same_v<T, ExtraPopup>) {
            return left.binding == right.binding && left.flags == right.flags &&
                std::equal(left.rows.begin(), left.rows.end(), right.rows.begin(), [](auto x, auto y) {
                    return x.left==y.left && x.right==y.right && x.top==y.top && x.bottom==y.bottom;
                });
        } else if constexpr (std::is_same_v<T, TitleActions>) {
            return left==right;
        } else if constexpr (std::is_same_v<T, at1_dialogue_pointer::Snapshot>) {
            return left.context == right.context && left.rect == right.rect &&
                left.text == right.text && left.identity == right.identity;
        } else if constexpr (std::is_same_v<T, at1_pointer::Snapshot>) {
            return same_choice(left, right);
        } else if constexpr (std::is_same_v<T, at1_crafting_pointer::Snapshot>) {
            return same_menu(left, right);
        } else {
            return same_surface(left, right);
        }
    }, a.data);
}
void Coordinator::publish_geometry(const MenuActions &s) {
    namespace pg=::at1::presented_geometry;
    if (!pg::active || pg::active.identity.source!=s.frame ||
        pg::active.identity.epoch!=s.epoch || pg::active.identity.owner!=std::uint32_t(s.owner)) return;
    try {
        pg::Source source;source.ticket=pg::active;
        auto author=std::make_shared<const MenuActions>(s);
        if (!geometry_author_ || !same_geometry_actions(*geometry_author_,s))
            geometry_actions_revision_=source.ticket.identity.serial;
        geometry_author_=std::move(author);
        source.actions=geometry_author_;source.actions_revision=geometry_actions_revision_;
        const auto add=[&](auto r) {pg::add(source,{r.left,r.top,r.right,r.bottom});};
        if (s.owner==Owner::title_extra) {
            for (const auto &row : std::get<ExtraPopup>(s.data).rows) add(row);
        } else if (s.owner==Owner::title) {
            const auto &ui=std::get<TitleActions>(s.data);
            for(unsigned i=0;i<ui.count;++i) {
                const auto r=ui.rows[i];
                source.bounds[source.count++]={r.left,r.top,r.right,r.bottom};
            }
        } else if (s.owner==Owner::shop) {
            const auto &ui = std::get<ShopActions>(s.data);
            if(ui.shop_valid)for(const auto &r:ui.shop.rows)if(r.ordinal>=0)add(r.rect);
            if(ui.quantity_valid)add(ui.quantity.panel);
            if(ui.shop_confirmation_valid)for(const auto r:ui.shop_confirmation.rows)add(r);
        } else if (s.owner==Owner::choice) {
            const auto &ui = std::get<at1_pointer::Snapshot>(s.data);
            for(int i=0;i<ui.count && i<int(ui.items.size());++i)add(ui.items[i].rect);
        } else if (s.owner==Owner::main_menu) {
            const auto &ui = std::get<at1_crafting_pointer::Snapshot>(s.data);
            if (pg::parts!=static_cast<unsigned>(ui.count)) return;
            source.left_docked=true;
            for(int i=0;i<ui.count && i<int(ui.items.size());++i)add(ui.items[i].rect);
        } else if (s.owner==Owner::items) {
            const auto &ui = std::get<ItemsActions>(s.data);
            if(ui.items_list_valid)for(const auto &r:ui.items.rows)if(r.ordinal>=0)add(r.rect);
            if(ui.items_tabs_valid)for(const auto r:ui.item_tabs.tabs)add(r);
        } else if (s.owner==Owner::items_confirmation) {
            const auto &ui = std::get<at1_items_confirmation::Snapshot>(s.data);
            for(const auto r:ui.tabs)add(r);
        } else if (s.owner==Owner::items_target) {
            const auto &ui = std::get<at1_items_target::Snapshot>(s.data);
            for(const auto &r:ui.cards)if(r.visible)add(r.rect);
        } else if (s.owner==Owner::recipe) {
            const auto &ui = std::get<at1_recipe_pointer::Snapshot>(s.data);
            for(const auto &r:ui.rows)if(r.ordinal>=0)add(r.rect);
        } else if (s.owner==Owner::dialogue) {
            const auto &ui = std::get<at1_dialogue_pointer::Snapshot>(s.data);
            add(ui.rect);source.dialogue_serial=ui.side_serial;
            source.dialogue_slot=ui.context.slot;
        }
        pg::publish(std::move(source));
    } catch (const std::bad_alloc &) {} // no input admission without the immutable author
}
void Coordinator::flush(std::span<const std::uint8_t> ram) {
    presentation_.drain([&](auto ready) {
    for (auto &[source, result, frame] : ready) {
        if (!result.shown || (source && (source->epoch != epoch_ || source->owner != owner_))) continue;
        if (owner_==Owner::pc_page && recover_system(frame,result.viewport_matches)) continue;
        Submitted displayed(frame);
        if (!source) {
            const auto &image=result.geometry;
            if (!result.viewport_matches || !image || !image->actions || image->identity.epoch!=epoch_ ||
                image->identity.owner!=std::uint32_t(owner_) || !transport_.image_current(image)) {
                if (visible_geometry_ && !transport_.image_current(visible_geometry_)) revoke_presented();
                continue;
            }
            displayed.epoch=epoch_;
            displayed.owner=owner_;
        }
        auto &s = source ? *source : displayed;
        const bool viewport_matches = s.viewport_matches && result.viewport_matches;
        auto geometry = std::move(result.geometry);
        if (geometry && geometry->actions && geometry->identity.source<=s.frame &&
            geometry->identity.epoch==epoch_ && geometry->identity.owner==std::uint32_t(owner_) &&
            geometry->identity.viewport==environment_.revision() && transport_.image_current(geometry)) {
            const auto author=std::static_pointer_cast<const MenuActions>(geometry->actions);
            if (author->frame==geometry->identity.source && author->epoch==epoch_ && author->owner==owner_) {
                // A retained image can carry actions from an earlier source.
                if (author->frame != s.frame || !std::holds_alternative<MenuActions>(s.data)) {
                    s.data = *author;
                    s.frame = author->frame;
                }
                const at1_pointer::Viewport viewport{geometry->left,geometry->top,geometry->width,geometry->height,geometry->identity.viewport};
                std::visit([&](auto &ui) {
                    using T = std::decay_t<decltype(ui)>;
                    if constexpr (std::is_same_v<T, ShopActions>) {
                        ui.shop.viewport = ui.quantity.viewport = ui.shop_confirmation.viewport = viewport;
                    } else if constexpr (std::is_same_v<T, ItemsActions>) {
                        ui.items.viewport = ui.item_tabs.viewport = viewport;
                    } else if constexpr (!std::is_same_v<T, at1_dialogue_pointer::Snapshot> && !std::is_same_v<T,TitleActions>) {
                        ui.viewport = viewport;
                    }
                }, std::get<MenuActions>(s.data).data);
            } else geometry.reset();
        } else geometry.reset();
        if (!source && (!geometry || !std::get<MenuActions>(s.data).viewport_matches)) continue;
        visible_geometry_=geometry;
        if (owner_==Owner::field) {
            auto *field = std::get_if<at1_field_pointer::Image>(&s.data);
            const auto playout_ticks=transport_.source_history_ticks(s.frame);
            if (frame_>=s.frame && frame_-s.frame>2+playout_ticks && !transport_.field_scene_current(s.frame))
                continue; // An older completion cannot revoke the visible field or a walk in progress.
            if (!field || frame_<s.frame || !viewport_matches ||
                !field_unblocked(ram) || field->frame!=s.frame ||
                field->viewport!=environment_.revision() || field->wide!=environment_.wide_layout() ||
                !field_.matches(*field,ram)) {
                transport_.clear();
                field_.revoke_picture();
                continue;
            }
            field_.remember(*field);
            desktop_input::Surface field_surface{desktop_input::SurfaceKind::menu,epoch_,s.frame,false,true};
            field_surface.scene_pointer=desktop_input::ScenePointer::field;
            publish_surface(field_surface);
            continue;
        }
        if (std::holds_alternative<std::monostate>(s.data) || !image_fresh(s.frame)) {
            revoke_presented();
            continue;
        }
        // Source keyboard ownership does not depend on a coordinate transform.
        // A mismatched viewport revokes pointer actions until a matching ACK.
        if (!viewport_matches && owner_!=Owner::pc_page && owner_!=Owner::main_menu && owner_!=Owner::choice &&
            owner_!=Owner::items_target && owner_!=Owner::items_confirmation && owner_!=Owner::recipe && owner_!=Owner::items && owner_!=Owner::battle && owner_!=Owner::save_slots && owner_!=Owner::title && owner_!=Owner::title_extra && owner_!=Owner::music_hall && owner_!=Owner::movie_theater && owner_!=Owner::gallery && owner_!=Owner::grathnode && owner_!=Owner::reyvateil && native_menu_spec(owner_)==nullptr) { revoke(); continue; }
        if (!viewport_matches) {
            main_cancel_pending_=false;main_cancel_image_={};
            transport_.clear();menu_.cancel();recipe_.cancel_actions();items_.cancel_actions();items_pending_=false;battle_.cancel();
            recipe_pending_=battle_pending_=false;
            battle_acked_.clear();
        }
        const auto publish_keyboard = [&](auto &navigation, const auto &live) {
            using Binding = std::decay_t<decltype(live)>;
            const auto &binding = std::get<Binding>(s.data);
            if (binding != live) return;
            transport_.clear();
            navigation = binding;
            desktop_input::keyboard_navigation().publish(frame_, environment_.revision());
        };
        if (owner_ == Owner::music_hall) {
            publish_keyboard(music_navigation_, music_binding(ram));
        } else if (owner_ == Owner::grathnode) {
            publish_keyboard(grathnode_navigation_, grathnode_binding(ram));
        } else if (owner_ == Owner::reyvateil) {
            publish_keyboard(reyvateil_navigation_, reyvateil_binding(ram));
        } else if (owner_ == Owner::gallery) {
            publish_keyboard(gallery_navigation_, gallery_binding(ram));
        } else if (owner_ == Owner::movie_theater) {
            publish_keyboard(movie_navigation_, movie_binding(ram));
        } else if (owner_ == Owner::title_extra) {
            const auto live = extra_binding(ram);
            const auto *actions = std::get_if<MenuActions>(&s.data);
            if (!actions) {
                publish_keyboard(extra_navigation_, live);
            } else if (std::get<ExtraPopup>(actions->data).binding == live) {
                extra_navigation_ = live;
                desktop_input::keyboard_navigation().publish(frame_, environment_.revision());
                if (geometry && viewport_matches) {
                    menu_surface_ = geometry->actions_revision;
                    desktop_input::Surface surface{desktop_input::SurfaceKind::menu,menu_surface_,s.frame};
                    surface.can_hover = true;
                    publish_surface(surface);
                } else transport_.clear();
            } else revoke_presented();
        } else if (owner_ == Owner::title) {
            const auto *actions=std::get_if<MenuActions>(&s.data);
            const auto binding=actions ? std::get<TitleActions>(actions->data).binding : std::get<KeyboardMenuBinding>(s.data);
            if (binding!=title_binding(ram)) { revoke_presented(); continue; }
            title_navigation_=binding;
            const bool start=binding.phase==1;
            if (!start) desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
            if (actions && geometry) {
                menu_surface_=geometry->actions_revision;
                // The original Press Start callback accepts Circle. Its single
                // caption uses the generation-checked, one-shot confirm pulse.
                const auto kind=start ? desktop_input::SurfaceKind::dialogue : desktop_input::SurfaceKind::menu;
                desktop_input::Surface surface{kind,menu_surface_,s.frame,start};
                surface.can_hover=!start;
                publish_surface(surface);
            } else transport_.clear();
        } else if (owner_ == Owner::save_slots) {
            publish_keyboard(save_navigation_, save_binding(ram));
        } else if (owner_==Owner::pc_page) {
            present_system(std::get<at1_system_menu::PointerSnapshot>(s.data),viewport_matches,0);
        } else if (native_menu_spec(owner_)!=nullptr) {
            const auto *shop = owner_ == Owner::shop
                ? &s.template menu<ShopActions>() : nullptr;
            const auto &binding = shop ? shop->equipment : std::get<KeyboardMenuBinding>(s.data);
            if (!(binding == keyboard_menu_binding(ram))) continue;
            if(shop) {
                const bool confirmation=shop->shop_confirmation_valid && geometry && viewport_matches && shop->shop_confirmation.binding==shop_confirmation_binding(ram) && at1_shop_pointer::confirmation_rows_match(ram,shop->shop_confirmation);
                if(confirmation!=shop_confirm_presented_valid_ || (confirmation&&!at1_shop_pointer::same_confirmation(shop_confirm_presented_,shop->shop_confirmation))){
                    transport_.clear();shop_confirm_pending_=-1;if(!serial(menu_surface_))return;
                }
                shop_confirm_presented_=shop->shop_confirmation;shop_confirm_presented_valid_=confirmation;
                const bool quantity=shop->quantity_valid && geometry && viewport_matches && shop->quantity.binding==shop_quantity_binding(ram) && at1_shop_pointer::quantity_matches(ram,shop->quantity);
                if(quantity!=quantity_presented_valid_ || (quantity&&!at1_shop_pointer::same_quantity(quantity_presented_,shop->quantity))) {
                    transport_.clear();quantity_operand_=0;if(!serial(menu_surface_))return;
                }
                quantity_presented_=shop->quantity;quantity_presented_valid_=quantity;
                const bool pointer=shop->shop_valid && geometry && viewport_matches && shop->shop.binding==shop_binding(ram) && shop_.active(ram);
                if(pointer!=shop_presented_valid_ || (pointer&&!at1_shop_pointer::same_surface(shop_presented_,shop->shop))) {
                    transport_.clear();shop_.cancel_actions();shop_pending_=false;if(!serial(menu_surface_))return;
                }
                shop_presented_=shop->shop;shop_presented_valid_=pointer;
                if(pointer||quantity||confirmation)publish_surface({desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,true,true});
                else transport_.clear();
            } else transport_.clear(); // other source-owned native menus remain keyboard-only
            equipment_navigation_=binding;
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        } else if (owner_==Owner::battle) {
            auto &image = std::get<at1_battle_pointer::Snapshot>(s.data);
            if (!(image.binding==battle_identity_) || consumed_battle_==image.binding.generation) continue;
            const bool pointer=viewport_matches;
            image.playout_ticks=transport_.source_history_ticks(image.frame);
            if (!pointer || !battle_presented_valid_ || !at1_battle_pointer::same_identity_surface(battle_presented_,image)) {
                transport_.clear(); battle_.cancel(); battle_pending_=false;
                battle_acked_.clear();
                if (!serial(menu_surface_)) return;
            }
            battle_presented_=image; battle_presented_valid_=pointer;
            const bool target=image.binding.stage==at1_battle_pointer::Stage::target;
            if (pointer) {
                battle_acked_.remember(image);
                desktop_input::Surface surface{desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,target,true};
                surface.scene_pointer=target ? desktop_input::ScenePointer::battle_targets : desktop_input::ScenePointer::battle_commands;
                publish_surface(surface);
            }
            else transport_.clear(); // source ACK admits keys, never guessed wide hits
            battle_navigation_=image.binding;
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        } else if(owner_==Owner::items_target) {
            const auto &ui = s.template menu<at1_items_target::Snapshot>();
            if(ui.binding!=item_target_.binding()||!at1_items_target::active(ram,item_target_.binding()))continue;
            const bool pointer=viewport_matches&&geometry;
            if(pointer!=item_target_presented_valid_||(pointer&&!at1_items_target::same_surface(item_target_presented_,ui))){
                transport_.clear();item_target_pending_=-1;if(!serial(menu_surface_))return;
            }
            item_target_presented_=ui;item_target_presented_valid_=pointer;
            if(pointer)publish_surface({desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,true});else transport_.clear();
            items_navigation_=items_.binding();desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        } else if(owner_==Owner::items_confirmation) {
            const auto &ui = s.template menu<at1_items_confirmation::Snapshot>();
            if(!(ui.binding==items_.binding())||!at1_items_confirmation::active(ram,items_.binding()))continue;
            const bool pointer=viewport_matches&&geometry;
            if(pointer!=item_confirm_presented_valid_ || (pointer&&!at1_items_confirmation::same_surface(item_confirm_presented_,ui))) {
                transport_.clear();item_confirm_pending_=-1;if(!serial(menu_surface_))return;
            }
            item_confirm_presented_=ui;item_confirm_presented_valid_=pointer;
            if(pointer)publish_surface({desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,true});else transport_.clear();
            items_navigation_=items_.binding();desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        } else if (owner_==Owner::items) {
            const auto &ui = s.template menu<ItemsActions>();
            const auto binding=items_.binding();
            if (((ui.items_list_valid||ui.items_empty_valid) && !(ui.items.binding==binding)) ||
                (ui.items_tabs_valid && !(ui.item_tabs.binding==binding))) continue;
            const bool lists=(ui.items_list_valid&&items_.active(ram))||(ui.items_empty_valid&&items_.empty_active(ram));
            const bool tabs=ui.items_tabs_valid&&at1_items_categories::active(ram,binding);
            if(!lists&&!tabs)continue;
            // An empty list has no row hit geometry. Its cancel-only surface is
            // backed by the completed category draw, not a fabricated list row.
            const bool list_pointer=lists && (!ui.items_empty_valid||tabs) && viewport_matches && geometry;
            const bool tab_pointer=tabs && viewport_matches && geometry;
            if (list_pointer!=items_presented_valid_ || tab_pointer!=item_tabs_presented_valid_ ||
                (list_pointer&&!at1_items_pointer::same_surface(items_presented_,ui.items)) ||
                (tab_pointer&&!at1_items_categories::same_surface(item_tabs_presented_,ui.item_tabs))) {
                transport_.clear(); items_.cancel_actions(); items_pending_=false;
                if (!serial(menu_surface_)) return;
            }
            items_presented_=ui.items; items_presented_valid_=list_pointer;
            item_tabs_presented_=ui.item_tabs;item_tabs_presented_valid_=tab_pointer;
            if(items_presented_valid_||item_tabs_presented_valid_) publish_surface({desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,items_presented_valid_,true});
            else transport_.clear(); // keyboard uses source ACK, never guessed wide coordinates
            items_navigation_=binding;
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        } else if (owner_==Owner::recipe) {
            const auto &ui = s.template menu<at1_recipe_pointer::Snapshot>();
            if (!(ui.binding==recipe_.binding()) || consumed_recipe_==ui.binding.generation) continue;
            if (!recipe_presented_valid_ || !at1_recipe_pointer::same_surface(recipe_presented_,ui) || !geometry) {
                transport_.clear(); recipe_.cancel_actions(); recipe_pending_=false;
                if (!serial(menu_surface_)) return;
            }
            recipe_presented_=ui; recipe_presented_valid_=viewport_matches && geometry;
            if (recipe_presented_valid_) publish_surface({desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,(ui.selector_flags&0x400)!=0,true});
            else transport_.clear(); // source ACK admits keys, never guessed wide hits
            recipe_navigation_=ui.binding;
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        } else if (owner_==Owner::choice) {
            const auto &ui = s.template menu<at1_pointer::Snapshot>();
            if (!(ui.binding==choice_.binding()) || consumed_choice_==ui.binding.generation) continue;
            // Runtime supplies only native lifetime. Its old same-clock queue is
            // not submitted: all consumers share THIS producer-token mailbox.
            const bool pointer=viewport_matches && geometry;
            if (pointer!=choice_presented_valid_ || (pointer&&!same_choice(choice_presented_,ui))) {
                transport_.clear();
                choice_bridge_.cancel();
                if (!serial(menu_surface_)) return;
            }
            choice_presented_valid_=pointer;
            if (pointer) {
                choice_presented_=ui;
                publish_surface({desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,false});
            }
            // The original selector accepts keys independently of pointer geometry.
            choice_navigation_=ui.binding;
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        } else if (owner_==Owner::dialogue) {
            const auto &ui = s.template menu<at1_dialogue_pointer::Snapshot>();
            if (!geometry || !ui.frame) {
                dialogue_.revoke_presented();
                continue;
            }
            dialogue_.publish_presented(ram,ui,frame_,geometry);
        } else if (owner_==Owner::main_menu) {
            const auto &ui = s.template menu<at1_crafting_pointer::Snapshot>();
            if (!(ui.binding==main_menu_binding()) || consumed_menu_==ui.binding.generation) continue;
            if (!presented_valid_ || !same_menu(presented_,ui)) {
                main_cancel_pending_=false;main_cancel_image_={};
                transport_.clear();
                if (!serial(menu_surface_)) return;
            }
            presented_=ui; presented_valid_=viewport_matches && geometry;
            if (presented_valid_) publish_surface({desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,(ui.selector_flags&0x400)!=0});
            else transport_.clear();
            main_navigation_=ui.binding;
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        }
    }
    });
}
void Coordinator::frame_boundary(std::span<const std::uint8_t> ram) {
    refresh(ram);
    if (presentation_.has_acknowledged())flush(ram);
}
bool Coordinator::field_unblocked(std::span<const std::uint8_t> ram) const {
    const auto battle=u32(ram,0x863dd0);
    if(!field_enabled_||!environment_.available()||menu_depth_||framework_depth_||
       save_entry_stack_||equipment_entry_stack_||equipment_object_||title_session_.object()||
       extra_session_.object()||items_.binding().active||recipe_.binding().active||
       at1_system_menu::pointer_live()||(battle&&range(ram,battle,0x1b2ba0)))
        return false;
    const auto c=choice_.binding();
    if(c.generation&&c.group>=0&&range(ram,c.descriptor,1111)&&ram[c.descriptor+1110])return false;
    constexpr auto b=at1_dialogue_pointer::base;
    if (!range(ram,b,2420)) return false;
    if (!ram[b+2410]) return true;
    // The dialogue input mode survives both the last balloon and a pool
    // reset. Only an assigned current index or a live slot still owns it.
    if (u16(ram,b+2400)!=0xffff) return false;
    for (unsigned i=0;i<5;++i)
        if (u16(ram,b+i*at1_dialogue_pointer::stride)!=0xffff) return false;
    return true;
}
void Coordinator::field_observe(Cpu &c,std::uint32_t pc,std::span<std::uint8_t> ram) {
    if(!field_enabled_)return;
    using namespace at1_field_pointer;
    const Site *site=nullptr;
    for(const auto &s:sites)if(s.pc==pc){site=&s;break;}
    if(!site||!range(ram,pc,4)||u32(ram,pc)!=site->word){field_enabled_=false;if(owner_==Owner::field)handoff(Owner::none);return;}
#ifdef _WIN32
    // Scoped to the EE route; record just the collision result for the input's
    // first actual movement candidate. Position remains authored and read-only.
    struct InputAttempt {
        std::uint64_t frame{};
        Position before{};
    };
    static InputAttempt input_attempt;
#endif
    if(pc==sweep_pc) {
        if(owner_==Owner::field) {
#ifdef _WIN32
            if (input_attempt.frame && input_attempt.frame==collection_token_ &&
                motion_owner(c,ram,field_.stack(),sweep_pc)) {
                const auto after=position(ram,actor+96);
                at1_input_response::add(at1_input_response::sweep,{collection_token_,at1_input_response::qpc(),
                    std::bit_cast<std::uint32_t>(input_attempt.before[0]),std::bit_cast<std::uint32_t>(input_attempt.before[2]),
                    std::bit_cast<std::uint32_t>(after[0]),std::bit_cast<std::uint32_t>(after[2])});
            }
            input_attempt={};
#endif
            field_.after_sweep(c,ram,collection_token_);
        }
        return;
    }
    if(pc==begin_pc || pc==drive_pc)frame_boundary(ram);
    if(!field_unblocked(ram))return;
    if(pc==begin_pc) {
        if(!begin_owner(c,ram)){
            if(owner_==Owner::field)handoff(Owner::none);
            return;
        }
        if(owner_==Owner::none)handoff(Owner::field);
        if(owner_==Owner::field&&!field_.tick(area(ram),collection_token_,c.r[29].w[0]))
            handoff(Owner::none);
        return;
    }
    if(owner_!=Owner::field)return;
    if(pc==camera_pc) {
        const auto *world=ram.data()==PS2_RAM && ram.size()==kRamSize ?
            field_camera::world_matrix(c.r[14].w[0]) : nullptr;
        desktop_input::VisualCamera camera;
        if(const auto *source=field_camera::find(c.r[14].w[0])) {
            camera.identity=source->identity;camera.generation=source->generation;camera.source_sample=source->sample;
        }
        field_.capture(c,ram,collection_token_,environment_.revision(),environment_.wide_layout(),world,camera);
        return;
    }
    if(pc==draw_done_pc) {field_.draw_done(c,ram,collection_token_);return;}
    if(pc!=drive_pc||!field_.on_source_frame(ram,collection_token_)||
       !motion_owner(c,ram,field_.stack(),drive_pc))return;
    if(manual(c,ram)){field_.stop();transport_.clear();return;}
    desktop_input::PointerCommand command{}, latest{};
    bool have_click=false;
    // PointerBridge has a 16-entry mailbox. Resolve only the most recent
    // intent in this tick, never walking a stale queued direction first.
    for(unsigned n=0;n<16&&transport_.take(frame_,epoch_,command);++n) {
        if(command.action==desktop_input::PointerAction::cancel||command.action==desktop_input::PointerAction::activate){
            latest=command;have_click=true;
        }
    }
#ifdef _WIN32
    const bool observe=have_click && latest.action==desktop_input::PointerAction::activate &&
        at1_input_response::includes(latest.frame);
    bool observed_goal=false;
#endif
    if(have_click){
        if(latest.action==desktop_input::PointerAction::cancel)field_.stop();
        else {
            [[maybe_unused]] const bool accepted=field_.click(ram,latest.presented_frame,environment_.revision(),
                environment_.wide_layout(),latest.x,latest.y,latest.visual_camera);
#ifdef _WIN32
            if (observe) {
                at1_input_response::add(at1_input_response::goal,{latest.frame,latest.presented_frame,latest.generation,
                    std::uint32_t(latest.x),std::uint32_t(latest.y),collection_token_,at1_input_response::qpc(),
                    unsigned(accepted)});
                observed_goal=accepted;
            }
#endif
        }
    }
    [[maybe_unused]] const bool drove=field_.drive(c,ram,collection_token_);
#ifdef _WIN32
    if (observed_goal && drove) input_attempt={collection_token_,position(ram,actor+96)};
#endif
}

void Coordinator::menu_lifetime(Cpu &c, std::uint32_t pc, std::span<const std::uint8_t> ram) {
    const auto site=std::find_if(std::begin(menu_words),std::end(menu_words),[pc](const auto &w){return w[0]==pc;});
    if (site==std::end(menu_words)) return;
    if (u32(ram,pc)!=(*site)[1]) { cancel(); return; }
    const auto sp=c.r[29].w[0];
    if (pc==0x2bf4ec) {
        if (menu_depth_==menus_.size() || sp<44848 || !range(ram,sp-44848,44848)) { cancel(); return; }
        if (menu_depth_) menus_[menu_depth_-1].binding.active=false;
        handoff(Owner::none);
        menus_[menu_depth_++]={sp-44848,{}};
        return;
    }
    if (!menu_depth_) return; // never adopt a builder/resume without real entry
    auto &top=menus_[menu_depth_-1];
    if (pc==0x2bf064) {
        const auto mode=c.r[5].w[0];
        if (c.r[4].w[0]!=top.stack || sp!=top.stack || c.r[31].w[0]!=0x2bf544 || mode>2) {
            top.binding={}; handoff(Owner::none); return;
        }
        if (serial(menu_serial_)) top.binding={top.stack,menu_serial_,int(mode),at1_crafting_pointer::Consumer::main_menu,false};
    } else if (sp==top.stack) {
        if (pc==0x2bf544 && top.binding.generation) top.binding.active=true;
        if (pc==0x2bf5dc && top.binding.generation && c.r[18].w[0]==top.stack) {
            if (serial(menu_serial_)) { top.binding.generation=menu_serial_; top.binding.active=true; }
        }
        if (pc==0x2bf6ac || (pc==0x2bf5b0 && (c.r[2].w[0]==1 || c.r[2].w[0]==2))) {
            top.binding.active=false; handoff(Owner::none);
        }
        if (pc==0x2bf6cc) {
            top={}; --menu_depth_; handoff(Owner::none);
        }
    }
}
void Coordinator::before_instruction(Cpu &c, std::uint32_t pc, std::span<const std::uint8_t> ram) {
    if (!enabled_) return;
    if(pc==0x2bec78||pc==0x2bec40){items_observe(c,pc,ram);return;}
    if(pc==0x2bee10)items_observe(c,pc,ram);
    else {
        menu_lifetime(c,pc,ram);
        choice_.before_instruction(c,pc,ram);
        frame_boundary(ram);
    }
    if (pc==0x2bee10 && owner_==Owner::title_extra) capture_extra_popup(c, ram);
    if (pc==0x2bee10 && owner_==Owner::choice) {
        choice_collected_valid_=choice_bridge_.capture(ram,choice_.binding(),
            {pc,c.r[16].w[0],c.r[29].w[0],collection_token_},{0,0,65536,65536,environment_.revision()},choice_collected_);
    }
    if (pc==0x2bee10 && owner_==Owner::main_menu) {
        collected_valid_=menu_.capture(ram,main_menu_binding(),{pc,c.r[16].w[0],c.r[29].w[0],collection_token_},
                                      // Same source-bound cap/fill/text affine, in normalized fitted-viewport units.
                                      ::at1::ui_coordinates::source::normalized_viewport(environment_.wide_layout(),environment_.revision()),collected_);
    }
}
void Coordinator::battle_body_draw(const at1_battle_pointer::BodyDraw &draw, std::span<const std::uint8_t> ram) {
    if (enabled_ && owner_==Owner::battle && battle_identity_.stage==at1_battle_pointer::Stage::target)
        battle_.body_draw(ram,draw);
}

void Coordinator::battle_primitive_draw(const at1_battle_pointer::PrimitiveDraw &draw, std::span<const std::uint8_t> ram) {
    if(enabled_ && owner_==Owner::battle && battle_identity_.stage==at1_battle_pointer::Stage::command)
        battle_.primitive_draw(ram,draw);
}

void Coordinator::battle_observe(Cpu &c, at1_battle_pointer::Seam seam, std::span<const std::uint8_t> ram) {
    namespace bp=at1_battle_pointer;
    using bp::Seam;
    if (!enabled_) return;
    constexpr std::uint32_t sites[][2]={
        {0x1d04c8,0x27bdffa0},{0x1d0698,0xdfb00010},{0x1d07f0,0x0260102d},
        {0x2ba528,0x27bdff90},{0x2ba8b8,0xdfb10028},{0x2ba288,0x27bdfd80},
        {0x2ba510,0xdfb00000},{0x2b9df4,0x0c047a0c},
        {0x1d12e4,0x27bdffd0},{0x1d15c8,0xdfb00000},
        {0x1d149c,0xdfb00000},{0x1ced54,0x27bdff40},{0x1cf648,0xdfb00070},
        {0x1d573c,0x27bdffa0},{0x1db800,0x27bdffe0},
        {0x1e2704,0x27bdfff0},{0x1d5104,0x27bdfff0},{0x2b9da8,0xde0f0430},
        };
    const auto index=static_cast<unsigned>(seam), sp=c.r[29].w[0];
    if (index>=std::size(sites) || u32(ram,sites[index][0])!=sites[index][1]) { cancel(); return; }
    if (seam==Seam::command_enter) {
        revoke(); owner_=Owner::none; serial(epoch_);
        battle_identity_={}; battle_setup_sp_=battle_setup_owner_=0;
        const auto b=c.r[4].w[0];
        // Actual stage4 dispatcher -> setup, before the 96-byte prologue.
        // Entry token is consumed by ready; an address/settled bytes are no birth.
        if (range(ram,b,0x1b2ba0) && !(b&15) && u32(ram,0x863dd0)==b &&
            c.r[16].w[0]==b && c.r[17].w[0]==4 && c.r[31].w[0]==0x1cf830 &&
            !(sp&15) && sp>=96 && range(ram,sp-96,144) && u32(ram,sp+40)==0x1e1214) {
            battle_setup_sp_=sp-96; battle_setup_owner_=b;
        }
    } else if (seam==Seam::command_ready) {
        const auto b=c.r[19].w[0], a=c.r[18].w[0];
        const bool ready=battle_setup_sp_ && sp==battle_setup_sp_ && b==battle_setup_owner_ &&
            range(ram,b,0x1b2ba0) && u32(ram,0x863dd0)==b &&
            u32(ram,sp+88)==0x1cf830 && u32(ram,sp+136)==0x1e1214 &&
            a>=b+0xdfee0 && (a-b-0xdfee0)%35904==0 && (a-b-0xdfee0)/35904<23 &&
            range(ram,a,35904) && ram[a+35817] && u32(ram,a+32)==0 &&
            u32(ram,a+36)==std::uint32_t(at1_battle_initiative::encounter.acting(b));
        battle_setup_sp_=battle_setup_owner_=0;
        revoke(); owner_=Owner::none; serial(epoch_);
        battle_identity_={};
        if (ready && serial(battle_serial_)) {
            battle_identity_={b,a,battle_serial_,bp::Stage::command,true};
            battle_turn_=u32(ram,a+36);
        }
    } else if (seam==Seam::command_return) {
        // End of EVERY evaluation (-1 included). Only a real setup can rearm
        // after a non-loop return; native cancel remains the original consumer.
        battle_.cancel(); battle_pending_=false;
        if (battle_identity_.active && (c.r[18].w[0]!=battle_identity_.owner ||
            u32(ram,sp+32)!=0x1cf874 || c.r[19].sw[0]!=-1)) {
            revoke(); battle_identity_.active=false; battle_identity_.stage=bp::Stage::unsupported;
        }
    } else if (seam==Seam::target_enter) {
        revoke(); owner_=Owner::none; serial(epoch_);
        battle_identity_={}; battle_setup_sp_=battle_setup_owner_=0;
        const auto b=c.r[4].w[0];
        if (range(ram,b,0x1b2ba0) && !(b&15) && u32(ram,0x863dd0)==b &&
            c.r[16].w[0]==b && c.r[17].w[0]==6 && c.r[31].w[0]==0x1cf830 &&
            !(sp&15) && sp>=48 && range(ram,sp-48,96) && u32(ram,sp+40)==0x1d12d8) {
            battle_setup_sp_=sp-48; battle_setup_owner_=b;
        }
    } else if (seam==Seam::target_ready) {
        const auto b=c.r[18].w[0]; unsigned actor=0;
        const bool ready=battle_setup_sp_ && sp==battle_setup_sp_ && b==battle_setup_owner_ &&
            range(ram,b,0x1b2ba0) && u32(ram,0x863dd0)==b &&
            u32(ram,sp+40)==0x1cf830 && u32(ram,sp+88)==0x1d12d8;
        if (ready) for (unsigned slot=0;slot<23;++slot) {
            const auto a=b+0xdfee0+slot*35904;
            if (ram[a+35817] && u32(ram,a+32)==0 &&
                u32(ram,a+36)==std::uint32_t(at1_battle_initiative::encounter.acting(b))) {
                if (actor) { actor=0; break; } actor=a;
            }
        }
        battle_setup_sp_=battle_setup_owner_=0;
        revoke(); owner_=Owner::none; serial(epoch_); battle_identity_={};
        if (actor && serial(battle_serial_)) {
            battle_identity_={b,actor,battle_serial_,bp::Stage::target,true};
            battle_turn_=u32(ram,actor+36);
        }
    } else if (seam==Seam::target_return) {
        battle_.cancel(); battle_pending_=false;
        if (battle_identity_.active && (c.r[20].w[0]!=battle_identity_.owner ||
            u32(ram,sp+40)!=0x1cf874 || c.r[2].sw[0]!=-1)) {
            revoke(); battle_identity_.active=false; battle_identity_.stage=bp::Stage::unsupported;
        }
    } else if (seam==Seam::actor_reset) {
        const auto b=battle_identity_.owner, actor=c.r[4].w[0];
        if (b && actor>=b+0xdfee0 && (actor-b-0xdfee0)%35904==0 &&
            (actor-b-0xdfee0)/35904<23) {
            revoke(); battle_identity_.active=false; battle_identity_.stage=bp::Stage::unsupported;
            battle_setup_sp_=battle_setup_owner_=0;
        }
    }
    // Draw entry establishes the owner and collection token. Intermediate
    // primitives only add evidence to that draw; input and submission recheck RAM.
    switch(seam) {
    case Seam::icon_enter:
    case Seam::label_drawn:
    case Seam::draw_end:
    case Seam::target_draw_end:
    case Seam::body_enter:
    case Seam::body_renderer:
        break;
    default:
        frame_boundary(ram);
        break;
    }
    if (owner_!=Owner::battle) return;
    const auto b=battle_identity_; const auto w=b.owner+bp::ring_offset;
    if (seam==Seam::target_draw_begin && b.stage==bp::Stage::target) {
        battle_collected_valid_=false;
        // Body seams read original GS X/Y. Use the exact inverse of the
        // native wide scene's centered affine, only consumed after matched ACK.
        if (c.r[4].w[0]==b.owner) battle_.begin_draw(ram,b,collection_token_,
            ::at1::ui_coordinates::source::normalized_viewport(environment_.wide_layout(),environment_.revision()));
        else battle_.reset();
    } else if (seam==Seam::target_draw_end && b.stage==bp::Stage::target) {
        if (c.r[23].w[0]==b.owner)
            battle_collected_valid_=battle_.finish_draw(ram,b,battle_collected_);
    } else if (seam==Seam::body_enter || seam==Seam::body_renderer) {
        battle_.body_enter(ram,{sites[index][0],c.r[5].w[0],sp});
    } else if (seam==Seam::draw_begin && b.stage==bp::Stage::command) {
        battle_collected_valid_=false;
        if (c.r[5].w[0]==w) battle_.begin_draw(ram,b,collection_token_,
            ::at1::ui_coordinates::source::normalized_viewport(environment_.wide_layout(),environment_.revision()));
        else battle_.reset();
    } else if (seam==Seam::icon_enter) {
        battle_.icon_enter(ram,{0x2ba288,c.r[5].w[0],c.r[6].w[0],sp,c.r[31].w[0]});
    } else if (seam==Seam::label_drawn && b.stage==bp::Stage::command && c.r[17].w[0]==w && u32(ram,sp+24)==0x1cf1d0) {
        battle_.label_draw(ram,{0x2ba510,c.r[17].w[0],sp,c.r[31].w[0],c.r[16].w[0]});
        // Seal after the label. A refused label does not erase drawn icons.
        battle_collected_valid_=battle_.finish_draw(ram,b,battle_collected_);
    } else if(seam==Seam::before_ring_navigation && b.stage==bp::Stage::command) {
        battle_.cancel();battle_pending_=false;
        if(!battle_presented_valid_||consumed_battle_==b.generation)return;
        desktop_input::PointerCommand command{};
        if(!transport_.take(frame_,menu_surface_,command,true))return;
        const auto image=battle_acked_.find([&](const auto&s){return s.frame&&s.frame==command.presented_frame&&s.binding==b;});
        if(!image)return;
        const bp::Event event{bp::EventKind::primary_down,double(command.x),double(command.y),image->frame,environment_.revision()};
        battle_pending_=battle_.ring_wheel_input(event,*image,b,ram,{0x2b9da8,c.r[16].w[0],sp},
            {frame_,environment_.revision(),environment_.available(),true},command.action==desktop_input::PointerAction::increment?-1:1);
    } else if (seam==Seam::before_selector || seam==Seam::before_target_selector) {
        if(seam==Seam::before_selector&&b.stage==bp::Stage::command&&battle_pending_&&battle_.wheel_pending())return;

        battle_.cancel(); battle_pending_=false;
        if (!battle_presented_valid_ || consumed_battle_==b.generation) return;
        desktop_input::PointerCommand command{};
        for (unsigned n=0;n!=16 && transport_.take(frame_,menu_surface_,command);++n) {
            battle_.cancel();
            if ((!selects_row(command.action) && command.action!=desktop_input::PointerAction::cancel && command.action!=desktop_input::PointerAction::increment && command.action!=desktop_input::PointerAction::decrement) || command.x<0 || command.x>=65536 ||
                command.y<0 || command.y>=65536) continue;
            const auto found=battle_acked_.find([&](const auto &s) {
                return s.frame && s.frame==command.presented_frame && s.binding==b;
            });
            if (!found) continue; // unknown/retired image: NEVER latest fallback
            const auto &image=*found;
            const bool target=b.stage==bp::Stage::target;
            if (target != (seam==Seam::before_target_selector)) continue;
            const bp::Update update{target ? 0x1e2704u : 0x2b9df4u,target ? c.r[4].w[0] : c.r[16].w[0],sp};
            const bp::Environment environment{frame_,environment_.revision(),environment_.available(),true};
            if(command.action==desktop_input::PointerAction::increment||command.action==desktop_input::PointerAction::decrement){
                if(target && battle_.wheel_input(image,b,ram,update,environment,
                    command.action==desktop_input::PointerAction::increment?-1:1)){
                    battle_pending_=true;return;
                }
                continue;
            }
            if(command.action==desktop_input::PointerAction::cancel){
                if(target && battle_.cancel_input(image,b,ram,update,environment)){
                    battle_pending_=true;return; // original cancel operand/consumer, no setter
                }
                continue;
            }
            const bp::Event event{command.action == PointerAction::hover ? bp::EventKind::move : bp::EventKind::primary_down,
                double(command.x),double(command.y),image.frame,environment_.revision()};
            const auto action=battle_.activate(event,image,b,ram,update,environment);
            if (action.kind==bp::ActionKind::none || action.ordinal<0 || action.ordinal>=image.count) continue;
            if (target ? (action.command_id!=0 || action.setter_pc!=0x1e268c || action.ring!=b.owner+bp::target_offset ||
                          action.target_id<0 || action.target_id!=image.targets[action.ordinal].id) :
                         (action.setter_pc!=0x2baa74 || action.ring!=w || action.command_id!=image.ids[action.ordinal] ||
                          image.flags[action.ordinal]!=3)) continue;
            try {
                const bool done=target ? bp::focus_target(c,0x1e2704,action.ring,action.target_id) :
                                         kernel::set_battle_pointer_focus(c,0x2b9df4,w,action.ordinal);
                if (!done) { revoke(); return; }
            } catch (...) { revoke(); throw; } // preserve the native fatal/unwind state
            battle_pending_=action.kind==bp::ActionKind::confirm;
            return; // original command/target selector and its native consumer run next
        }
    }
}
void Coordinator::recipe_observe(Cpu &c, at1_recipe_pointer::Seam seam, std::span<const std::uint8_t> ram) {
    using at1_recipe_pointer::Seam;
    if (!enabled_) return;
    constexpr std::uint32_t sites[][2]={{0x317488,0x0c0c5caf},{0x312ec8,0x27bdffe0},
        {0x313558,0x01c0102d},{0x317490,0x0040882d},{0x142338,0x27bdffb0},
        {0x117e68,0x1000045e},{0x142704,0xdfb00000},{0x3132e8,0x000f7840}};
    const auto index=static_cast<unsigned>(seam);
    if (index>=std::size(sites) || u32(ram,sites[index][0])!=sites[index][1]) { cancel(); return; }
    if (seam==Seam::allocation_ready || seam==Seam::allocation_retire)
        recipe_.lifetime(sites[index][0],c.r[16].w[0]);
    else if (seam==Seam::recipe_enter) recipe_.lifetime(0x312ec8,c.r[4].w[0]);
    else if (seam==Seam::recipe_return) {
        recipe_.lifetime(0x313558,c.r[19].w[0],c.r[14].sw[0]);
        recipe_.cancel(); recipe_pending_=false; // end of this evaluation, even -1
    }
    if(seam!=Seam::row_rendered && seam!=Seam::list_rendered)frame_boundary(ram);
    if(owner_==Owner::shop) {
        if(seam==Seam::row_rendered) {
            if(c.r[21].w[0]==0x417c90)shop_confirm_.row(ram,c.r[29].w[0],c.r[21].w[0]);
            return;
        }
        const auto b=shop_binding(ram);const auto g=b.owner+2224,sp=c.r[29].w[0];
        if(!b.active)return;
        if(seam==Seam::list_begin && c.r[5].w[0]==g) {
            shop_collected_valid_=false;
            shop_.begin_draw(b,collection_token_,{0,0,65536,65536,environment_.revision()});
        } else if(seam==Seam::list_rendered && c.r[17].w[0]==g)
            shop_collected_valid_=shop_.finish_draw(ram,{0x142704,g,sp},shop_collected_);
        return;
    }
    if(owner_==Owner::items_confirmation) {
        if(seam==Seam::row_rendered && c.r[21].w[0]==0x417c90)item_confirm_.row(ram,c.r[29].w[0],c.r[21].w[0]);
        return;
    }
    if (owner_==Owner::items) {
        const auto b=items_.binding(); const auto g=b.owner+2704, sp=c.r[29].w[0];
        if(seam==Seam::row_rendered)for(unsigned i=0;i<8;++i) {
            const auto record=0x421260+48*(i<4?3+5*i:22+3*(i-4));
            if(c.r[21].w[0]==record) {
                const bool captured=item_tabs_.row(ram,sp,record);
                const bool packet=!environment_.wide_layout() || (range(ram,sp,1728) &&
                    at1_widescreen::session().consume_category_row(u32(ram,sp+1696),u32(ram,sp+1700),u32(ram,sp+1704)));
                if(!captured || !packet)::at1::presented_geometry::reject();
                return;
            }
        }
        if (seam==Seam::list_begin && c.r[5].w[0]==g) {
            items_collected_valid_=false;
            if(environment_.wide_layout())at1_widescreen::session().begin_list_capture();
            items_.begin_draw(b,collection_token_,::at1::ui_coordinates::source::normalized_viewport(environment_.wide_layout(),environment_.revision()));
        } else if (seam==Seam::row_rendered && range(ram,sp,2288) &&
                   u32(ram,sp+2216)==0x1163f4 && u32(ram,sp+2232)==g && u32(ram,sp+2256)==0x1425fc) {
            const bool captured=items_.row_draw(ram,{0x117e68,sp,c.r[21].w[0]});
            // The empty placeholder can draw a highlight without an item target.
            if (!captured && items_.empty_active(ram)) return;
            if(!captured || (environment_.wide_layout() && !at1_widescreen::session().consume_list_row(
                u32(ram,sp+1720),u32(ram,sp+1696),u32(ram,sp+1700),u32(ram,sp+1704),20*16)))
                ::at1::presented_geometry::reject();
        } else if (seam==Seam::list_rendered && c.r[17].w[0]==g) {
            items_collected_valid_=items_.finish_draw(ram,{0x142704,g,sp},items_collected_);
        }
        return;
    }
    if (owner_!=Owner::recipe) return;
    const auto b=recipe_.binding(); const auto g=b.owner+2416, sp=c.r[29].w[0];
    if (seam==Seam::list_begin && c.r[5].w[0]==g) {
        recipe_collected_valid_=false;
        if(environment_.wide_layout())at1_widescreen::session().begin_list_capture();
        recipe_.begin_draw(b,collection_token_,::at1::ui_coordinates::source::normalized_viewport(environment_.wide_layout(),environment_.revision()));
    } else if (seam==Seam::row_rendered && range(ram,sp,2288) &&
               u32(ram,sp+2216)==0x1163f4 && u32(ram,sp+2232)==g && u32(ram,sp+2256)==0x1425fc) {
        const bool captured=recipe_.row_draw(ram,{0x117e68,sp,c.r[21].w[0]});
        if(!captured || (environment_.wide_layout() && !at1_widescreen::session().consume_list_row(
            u32(ram,sp+1720),u32(ram,sp+1696),u32(ram,sp+1700),u32(ram,sp+1704),20*16)))
            ::at1::presented_geometry::reject();
    } else if (seam==Seam::list_rendered && c.r[17].w[0]==g) {
        recipe_collected_valid_=recipe_.finish_draw(ram,{0x142704,g,sp},recipe_collected_);
    } else if (seam==Seam::before_mapping) {
        // A pending pulse belongs to ONE update evaluation, not the next frame.
        recipe_.cancel(); recipe_pending_=false;
        if (consumed_recipe_==b.generation || c.r[19].w[0]!=b.owner) { revoke(); return; }
        if (!recipe_presented_valid_ || !image_fresh(recipe_presented_.frame) || native_pad_activity(ram)) {
            // Native pad/keyboard wins this evaluation. Retire pointer geometry
            // and queued clicks, not the authenticated keyboard source lifetime.
            recipe_presented_valid_=false;transport_.clear();return;
        }
        desktop_input::PointerCommand command{};
        for (unsigned n=0;n!=16 && transport_.take(frame_,menu_surface_,command);++n) {
            if(command.action==desktop_input::PointerAction::increment || command.action==desktop_input::PointerAction::decrement) {
                const auto action=list_scroll_batch(transport_,frame_,menu_surface_,command,[&](const auto &step,int from) {
                    return recipe_.scroll({at1_pointer::EventKind::move,double(step.x),double(step.y),recipe_presented_.frame,environment_.revision()},
                        step.action==desktop_input::PointerAction::increment?-1:1,recipe_presented_,b,ram,{0x3132e8,b.owner},from);
                });
                if(action.kind!=at1_pointer::ActionKind::focus)continue;
                if(!kernel::scroll_recipe_pointer_focus(c,0x3132e8,b.owner,action.ordinal,action.recipe_id)){revoke();return;}
                // The original clamp may shift rows. Require a fresh ACK before
                // another pointer command, and never turn a wheel into crafting.
                recipe_.cancel();recipe_presented_valid_=false;transport_.clear();return;
            }
            if(command.action==desktop_input::PointerAction::cancel) {
                // Exact source getter continuation and original 48-byte stage frame.
                if(c.r[17].w[0]!=b.owner+0x28000 || c.r[28].w[0]!=0xa7ea70 ||
                   (c.r[31].w[0]!=0x313154&&c.r[31].w[0]!=0x3132e4) || (sp&15) ||
                   sp<0xd27c90 || !range(ram,sp-32,80) ||
                   (sp-32<b.owner+0x2f630&&b.owner<sp+48) || u32(ram,sp+40)!=0x13cd18 ||
                   c.r[15].sd[0]!=recipe_presented_.selected)continue;
                if(recipe_.cancel_input({at1_pointer::EventKind::cancel,0,0,recipe_presented_.frame,environment_.revision()},recipe_presented_,b,ram,{0x3132e8,b.owner})) {
                    recipe_pending_=true;pending_input_frame_=command.frame;recipe_update_sp_=sp;transport_.clear();return;
                }
                continue;
            }
            const auto action = row_action(command, recipe_presented_, [&](auto event) {
                return recipe_.handle(event, recipe_presented_, b, ram, {0x3132e8, b.owner});
            });
            if (action.kind == at1_pointer::ActionKind::none) continue;
            if (!kernel::set_recipe_pointer_focus(c,0x3132e8,b.owner,action.ordinal,action.recipe_id)) { revoke(); return; }
            if (action.kind == at1_pointer::ActionKind::confirm) {
                recipe_pending_=true;pending_input_frame_=command.frame; recipe_update_sp_=sp;
            }
            return; // original 3132e8 mapping runs next, never manufactured here
        }
    }
}
void Coordinator::items_target_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    if(!enabled_)return;
    if(pc==0x11715c) {
        if(!range(ram,pc,4)||u32(ram,pc)!=0x100007a1){cancel();return;}
        if(owner_==Owner::shop) {
            const auto record=c.r[21].w[0];
            if(record==0x4284c0)quantity_.row(ram,c.r[29].w[0],record);
            if(record>=0x429510+72*48 && record<0x429510+77*48)
                shop_.row_draw(ram,{pc,c.r[29].w[0],record});
            return;
        }
    }
    const auto sp=c.r[29].w[0];
    if(pc==0x3285d8||pc==0x328628){
        if(u32(ram,pc)!=(pc==0x3285d8?0x00108400u:0x340cd6c0u)){cancel();return;}
        const auto parent=items_.binding();
        const bool intended=parent.active&&std::uint64_t(sp)+55072==parent.owner;
        if(!item_target_.lifetime(ram,parent,pc,sp)&&intended){cancel();return;}
    }
    if(pc!=0x11715c && pc!=0x2c1014 && pc!=0x2c22d4)frame_boundary(ram);
    if(owner_!=Owner::items_target)return;
    const auto b=item_target_.binding();
    if(pc==0x2c22a4){
        if(u32(ram,pc)!=0x27bdffe0){cancel();return;}
        item_target_collected_valid_=false;
        const bool began=item_target_.begin(ram,collection_token_,::at1::ui_coordinates::source::normalized_viewport(environment_.wide_layout(),environment_.revision()),c.r[5].w[0],c.r[31].w[0]);
        if(environment_.wide_layout())at1_widescreen::session().begin_party_capture(began?c.r[5].w[0]:0);
        return;
    }
    if(pc==0x11715c){
        const auto descriptor=c.r[21].w[0],base=b.owner+1584+16+212;
        if(descriptor>=base&&(descriptor-base)%5360==0&&(descriptor-base)/5360<8){
            const bool captured=item_target_.row(ram,sp,descriptor);
            const auto p=sp+416;
            if(!captured || (environment_.wide_layout() && !at1_widescreen::session().consume_party_frame(
                descriptor-212,u32(ram,p+4),u32(ram,p+8),u32(ram,p+12),u32(ram,p+16))))
                ::at1::presented_geometry::reject();
        }
        return;
    }
    if(pc==0x2c1014){
        if(u32(ram,pc)!=0x0c044e2d){cancel();return;}
        if(environment_.wide_layout() && !at1_widescreen::session().seal_party_card(c))
            ::at1::presented_geometry::reject();
        return;
    }
    if(pc==0x2c22d4){
        if(u32(ram,pc)!=0xdfb00000){cancel();return;}
        item_target_collected_valid_=item_target_.finish(ram,sp,c.r[16].w[0],item_target_collected_);
        if(environment_.wide_layout()) {
            unsigned visible=0;
            if(item_target_collected_valid_)for(unsigned i=0;i<8;++i)
                if(item_target_collected_.cards[i].visible&&item_target_collected_.cards[i].actor>=0)visible|=1u<<i;
            if(!at1_widescreen::session().consume_party_grid(c.r[16].w[0],visible))
                ::at1::presented_geometry::reject();
        }
        return;
    }
    if(pc!=0x2c20cc)return;
    if(u32(ram,pc)!=0x27bdffe0){cancel();return;}
    if(native_pad_activity(ram)) {
        item_target_pending_=-1;transport_.clear();return;
    }
    if(item_target_pending_!=-1){if(frame_<pending_input_frame_||frame_-pending_input_frame_>2)revoke();return;}
    if(!item_target_presented_valid_||!image_fresh(item_target_presented_.frame))return;
    desktop_input::PointerCommand command{};
    if(!transport_.take(frame_,menu_surface_,command))return;
    pending_input_frame_=command.frame;
    if(command.action==desktop_input::PointerAction::cancel){
        if((item_target_presented_.flags&0x400)&&c.r[4].w[0]==b.owner+1584&&c.r[16].w[0]==b.owner+1584&&c.r[17].w[0]==b.owner&&
           c.r[31].w[0]==(item_target_presented_.phase==1?0x328414u:0x328070u)&&std::uint64_t(sp)+80==b.owner&&range(ram,sp,80)&&
           u32(ram,sp+16)==0x13cd18&&u32(ram,sp+64)==0x328620&&
           at1_items_target::matches_after_focus(ram,item_target_presented_,item_target_presented_.selected))item_target_pending_=-2;
        return;
    }
    if(!selects_row(command.action))return;
    const auto target=item_target_.hit(ram,item_target_presented_,command.x,command.y,environment_.revision());
    if(target<0)return;
    if(item_target_presented_.phase==1){
        // All-highlight mode has no per-actor focus change. Admit only the exact
        // original stage-1 input call; the original selector still consumes it.
        if(c.r[4].w[0]!=b.owner+1584||c.r[16].w[0]!=b.owner+1584||c.r[17].w[0]!=b.owner||
           c.r[31].w[0]!=0x328414||std::uint64_t(sp)+80!=b.owner||
           u32(ram,sp+16)!=0x13cd18||u32(ram,sp+64)!=0x328620||
           !at1_items_target::matches_after_focus(ram,item_target_presented_,target)){revoke();return;}
    }else if(!kernel::select_items_target(c,b.owner,b.parent.owner,target)){revoke();return;}
    if(command.action == PointerAction::activate) item_target_pending_=target;
}
void Coordinator::shop_quantity_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    if(!enabled_)return;
    const unsigned word=pc==0x30944c?0x27bdffe0u:pc==0x309578?0x0c044e2du:pc==0x11f7e4?0x27bdfff0u:pc==0x11fa74?0xdfbf0008u:0;
    if(!word||!range(ram,pc,4)||u32(ram,pc)!=word){cancel();return;}
    frame_boundary(ram);const auto sp=c.r[29].w[0];
    if(pc==0x11fa74){if(sp==quantity_stack_){quantity_operand_=quantity_stack_=0;}return;}
    const auto b=shop_quantity_binding(ram);if(!b.active)return;
    if(pc==0x30944c){
        quantity_collected_valid_=false;
        quantity_.begin(ram,b,collection_token_,{0,0,65536,65536,environment_.revision()},c.r[5].w[0],c.r[31].w[0]);return;
    }
    if(pc==0x309578){
        quantity_collected_valid_=quantity_.finish(ram,sp,c.r[17].w[0],quantity_collected_);return;
    }
    // PRE original numeric control. Its caller is the active Shop widget, not
    // another invocation of the shared numeric selector in a hidden menu.
    quantity_operand_=quantity_stack_=0;
    if(c.r[4].w[0]!=b.owner+73408||c.r[31].w[0]!=0x309400||std::uint64_t(sp)+96!=b.stack||
       !range(ram,sp,48)||u32(ram,sp+16)!=(b.phase==6?0x2dc608u:0x2dcfbcu)||u32(ram,sp+40)!=0x13cd18)return;
    if(!quantity_presented_valid_||!image_fresh(quantity_presented_.frame)||
       native_pad_activity(ram)){transport_.clear();return;}
    desktop_input::PointerCommand command{};if(!transport_.take(frame_,menu_surface_,command))return;
    const int action=command.action==desktop_input::PointerAction::increment?1:command.action==desktop_input::PointerAction::decrement?-1:0;
    if(!action&&command.action!=desktop_input::PointerAction::activate&&command.action!=desktop_input::PointerAction::cancel)return;
    const auto direction=command.action==desktop_input::PointerAction::cancel ?
        (at1_shop_pointer::quantity_matches(ram,quantity_presented_)&&(u32(ram,b.owner+73408)&16)?0x4000u:0u):
        quantity_.direction(ram,quantity_presented_,command.x,command.y,action,environment_.revision());
    if(!direction)return;
    pending_input_frame_=command.frame;quantity_pending_=quantity_presented_;quantity_operand_=direction;quantity_stack_=sp-16;
    quantity_presented_valid_=false;transport_.clear();
}
std::uint32_t Coordinator::shop_quantity_pressed(Cpu&c,std::span<const std::uint8_t> ram,std::uint32_t original){
    if(!quantity_operand_)return original;
    frame_boundary(ram);const auto b=shop_quantity_binding(ram);const auto sp=c.r[29].w[0];
    if(original||native_pad_activity(ram)||!b.active||b!=quantity_pending_.binding||
       sp!=quantity_stack_||c.r[16].w[0]!=b.owner+73408||!range(ram,sp,64)||
       u32(ram,sp+8)!=0x309400||u32(ram,sp+32)!=(b.phase==6?0x2dc608u:0x2dcfbcu)||u32(ram,sp+56)!=0x13cd18||
       frame_<pending_input_frame_||frame_-pending_input_frame_>2||!image_fresh(quantity_pending_.frame)||
       !at1_shop_pointer::quantity_matches(ram,quantity_pending_)){
        quantity_operand_=quantity_stack_=0;return original;
    }
    return quantity_operand_; // operand only; the original pad word is untouched
}
void Coordinator::shop_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    if(!enabled_)return;
    if((pc!=0x2dc1f0 && pc!=0x2dcc9c)||!range(ram,pc,4)||u32(ram,pc)!=0x27bdfff0){cancel();return;}
    frame_boundary(ram);if(owner_!=Owner::shop)return;
    const auto b=shop_binding(ram);
    if(!b.active || !shop_.active(ram)){shop_.cancel();shop_pending_=false;return;}
    if(shop_pending_) {
        if(frame_>=shop_pending_frame_ && frame_-shop_pending_frame_<=2)return;
        revoke();return;
    }
    if(!shop_presented_valid_ || !image_fresh(shop_presented_.frame) ||
       native_pad_activity(ram)){shop_.cancel();transport_.clear();return;}
    desktop_input::PointerCommand command{};
    for(unsigned n=0;n<16 && transport_.take(frame_,menu_surface_,command);++n) {
        const at1_shop_pointer::Update update{pc,c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]};
        at1_pointer::Event e{at1_pointer::EventKind::primary_down,double(command.x),double(command.y),shop_presented_.frame,environment_.revision()};
        if(command.action==desktop_input::PointerAction::cancel){
            if(shop_.cancel_input(e,shop_presented_,b,ram,update)){shop_pending_=true;shop_pending_frame_=command.frame;}
            return;
        }
        const bool scrolling=command.action==desktop_input::PointerAction::increment || command.action==desktop_input::PointerAction::decrement;
        at1_shop_pointer::Action action{};
        if(scrolling)action=list_scroll_batch(transport_,frame_,menu_surface_,command,[&](const auto &step,int from) {
            return shop_.scroll({at1_pointer::EventKind::move,double(step.x),double(step.y),shop_presented_.frame,environment_.revision()},
                step.action==desktop_input::PointerAction::increment?-1:1,shop_presented_,b,ram,update,from);
        });
        else action = row_action(command, shop_presented_, [&](auto event) {
            return shop_.handle(event, shop_presented_, b, ram, update);
        });
        if(action.kind==at1_pointer::ActionKind::none)continue;
        if(!kernel::set_shop_pointer_focus(c,pc,b.owner,b.stack,action.ordinal,action.item_id,scrolling)){revoke();return;}
        if(scrolling){shop_.cancel();shop_presented_valid_=false;transport_.clear();}
        else if(action.kind==at1_pointer::ActionKind::confirm){shop_pending_=true;shop_pending_frame_=command.frame;}
        return;
    }
}
void Coordinator::items_observe(Cpu &c, std::uint32_t pc, std::span<const std::uint8_t> ram) {
    if (!enabled_) return;
    const auto sp=c.r[29].w[0];
    if(pc==0x2c54a4 || pc==0x2c54bc) {
        // Full source unit and ELF are pinned by instrumentation. At runtime,
        // ready/retire must still be the original stack-owner continuation.
        if (u32(ram,pc)!=(pc==0x2c54a4 ? 0x03a0202du : 0x2e100001u)) { cancel(); return; }
        items_.lifetime(pc,sp);
    }
    frame_boundary(ram);
    if(owner_==Owner::shop){
        const auto b=shop_confirmation_binding(ram);if(!b.active)return;
        if(pc==0x2bec78){
            if(u32(ram,pc)!=0x27bdffa0){cancel();return;}
            shop_confirm_collected_valid_=false;
            shop_confirm_.begin(ram,b,collection_token_,{0,0,65536,65536,environment_.revision()},c.r[5].w[0],c.r[31].w[0]);return;
        }
        if(pc==0x2bee10){
            if(u32(ram,pc)!=0xdfb00010){cancel();return;}
            shop_confirm_collected_valid_=shop_confirm_.finish(ram,sp,c.r[16].w[0],shop_confirm_collected_);return;
        }
        if(pc!=0x2bec40)return;
        if(u32(ram,pc)!=0x27bdfff0){cancel();return;}
        if(native_pad_activity(ram)) {
            shop_confirm_pending_=-1;transport_.clear();return;
        }
        if(shop_confirm_pending_!=-1){if(frame_<pending_input_frame_||frame_-pending_input_frame_>2)revoke();return;}
        if(!shop_confirm_presented_valid_||!image_fresh(shop_confirm_presented_.frame))return;
        desktop_input::PointerCommand command{};
        if(!transport_.take(frame_,menu_surface_,command))return;
        pending_input_frame_=command.frame;
        if(command.action==desktop_input::PointerAction::cancel){
            if((shop_confirm_presented_.selector_flags&0x400)&&c.r[4].w[0]==b.owner+1048&&c.r[16].w[0]==b.owner&&std::uint64_t(sp)+64==b.stack&&
               range(ram,sp,16)&&u32(ram,sp+8)==0x13cd18&&
               c.r[31].w[0]==(b.phase==1?0x2dbfe8u:b.phase==7?0x2dc788u:0x2dd13cu)&&
               at1_shop_pointer::confirmation_matches(ram,shop_confirm_presented_,shop_confirm_presented_.selected))shop_confirm_pending_=-2;
            return;
        }
        if(!selects_row(command.action))return;
        const int target=shop_confirm_.hit(ram,shop_confirm_presented_,command.x,command.y,environment_.revision());
        if(target<0)return;
        if(!kernel::select_shop_confirmation(c,b.owner,b.stack,target)){revoke();return;}
        if(command.action == PointerAction::activate) shop_confirm_pending_=target;
        return;
    }
    if(owner_==Owner::items_confirmation) {
        const auto b=items_.binding();
        if(pc==0x2bec78) {
            if(u32(ram,pc)!=0x27bdffa0){cancel();return;}
            item_confirm_collected_valid_=false;
            item_confirm_.begin(ram,b,collection_token_,{0,0,65536,65536,environment_.revision()},c.r[5].w[0],c.r[31].w[0]);return;
        }
        if(pc==0x2bee10) {
            if(u32(ram,pc)!=0xdfb00010){cancel();return;}
            item_confirm_collected_valid_=item_confirm_.finish(ram,sp,c.r[16].w[0],item_confirm_collected_);return;
        }
        if(pc!=0x2bec40)return;
        if(u32(ram,pc)!=0x27bdfff0){cancel();return;}
        if(native_pad_activity(ram)) {
            item_confirm_pending_=-1;transport_.clear();return;
        }
        if(item_confirm_pending_!=-1){if(frame_<pending_input_frame_||frame_-pending_input_frame_>2)revoke();return;}
        if(!item_confirm_presented_valid_||!image_fresh(item_confirm_presented_.frame))return;
        desktop_input::PointerCommand command{};
        if(!transport_.take(frame_,menu_surface_,command))return;
        pending_input_frame_=command.frame;
        if(command.action==desktop_input::PointerAction::cancel){
            if((item_confirm_presented_.selector_flags&0x400)&&c.r[4].w[0]==b.owner+28224&&c.r[16].w[0]==b.owner&&
               c.r[31].w[0]==0x2c5224&&std::uint64_t(sp)+176==b.owner&&range(ram,sp,176)&&
               u32(ram,sp+16)==0x13cd18&&(u32(ram,sp+64)==0x2c4f90||u32(ram,sp+64)==0x2c5010)&&
               u32(ram,sp+112)==0x13cd18&&u32(ram,sp+160)==0x2c54b0&&
               at1_items_confirmation::matches_after_focus(ram,item_confirm_presented_,item_confirm_presented_.selected))item_confirm_pending_=-2;
            return;
        }
        if(!selects_row(command.action))return;
        const auto target=item_confirm_.hit(ram,b,item_confirm_presented_,command.x,command.y,environment_.revision());
        if(target<0)return;
        if(!kernel::select_items_confirmation(c,b.owner,target)){revoke();return;}
        if(command.action == PointerAction::activate) item_confirm_pending_=target;
        return;
    }
    if(owner_!=Owner::items)return;
    const auto binding=items_.binding();
    if(pc==0x2c44cc) {
        if(u32(ram,pc)!=0x27bdffc0) {cancel();return;}
        item_tabs_collected_valid_=false;
        if(environment_.wide_layout())at1_widescreen::session().begin_category_capture();
        item_tabs_.begin(ram,binding,collection_token_,
            ::at1::ui_coordinates::source::normalized_viewport(environment_.wide_layout(),environment_.revision()),c.r[5].w[0],c.r[31].w[0]);return;
    }
    if(pc==0x2c479c) {
        if(u32(ram,pc)!=0xdfb00000) {cancel();return;}
        item_tabs_collected_valid_=item_tabs_.finish(ram,sp,c.r[19].w[0],item_tabs_collected_);return;
    }
    if(pc==0x2c4ad0) {
        if(u32(ram,pc)!=0x8e2f72f8) {cancel();return;}
        if(items_deferred_.valid||items_pending_||!item_tabs_presented_valid_||!image_fresh(item_tabs_presented_.frame)||native_pad_activity(ram))return;
        desktop_input::PointerCommand command{};
        if(!transport_.take(frame_,menu_surface_,command))return;
        const int tab=selects_row(command.action)?
            item_tabs_.hit(ram,binding,item_tabs_presented_,command.x,command.y,environment_.revision()):-1;
        if(tab<0) {items_deferred_={int(command.action),command.x,command.y,true,command.frame,menu_surface_};return;}
        if(tab==item_tabs_presented_.selected)return;
        if(!kernel::select_items_category(c,binding.owner,tab)) {revoke();return;}
        // Original category rebuild is next. Retire old rows, not inventory data.
        revoke();return;
    }
    if(pc!=0x2c4ca8) return;
    if(u32(ram,pc)!=0x000f7840) { cancel(); return; }
    const auto b=items_.binding();
    if(c.r[17].w[0]!=b.owner || (!items_.active(ram)&&!items_.empty_active(ram))) { revoke(); return; }
    // The native generic selector runs before phase-zero mapping. A click
    // therefore survives exactly until the next selector evaluation, never
    // rewriting the global pad word or manufacturing an inventory ID.
    if(items_pending_) {
        if(frame_>=items_pending_frame_ && frame_-items_pending_frame_<=2) return;
        items_.cancel(); items_pending_=false;
    }
    if(!items_presented_valid_ || !image_fresh(items_presented_.frame) ||
       native_pad_activity(ram)) { items_.cancel(); items_deferred_={}; transport_.clear(); return; }
    desktop_input::PointerCommand command{};
    const auto take=[&] {
        if(items_deferred_.valid) {
            const auto deferred=std::exchange(items_deferred_,{});
            if(deferred.surface!=menu_surface_ || frame_<deferred.frame || frame_-deferred.frame>2)return false;
            command.action=static_cast<desktop_input::PointerAction>(deferred.action);
            command.x=deferred.x;command.y=deferred.y;command.frame=deferred.frame;return true;
        }
        return transport_.take(frame_,menu_surface_,command);
    };
    for(unsigned n=0;n<16 && take();++n) {
        if(command.action==desktop_input::PointerAction::cancel){
            if(items_presented_.count==0&&(!item_tabs_presented_valid_||!at1_items_categories::matches(ram,item_tabs_presented_))){revoke();return;}
            at1_pointer::Event e{at1_pointer::EventKind::cancel,double(command.x),double(command.y),items_presented_.frame,environment_.revision()};
            if(c.r[16].w[0]==b.owner+1524&&std::uint64_t(sp)+96==b.owner&&c.r[31].w[0]==0x2c4ad0&&range(ram,sp,84)&&u32(ram,sp+32)==0x13cd18&&u32(ram,sp+80)==0x2c54b0&&items_.cancel_input(e,items_presented_,b,ram,{pc,b.owner})){items_pending_=true;items_pending_frame_=command.frame;}
            return;
        }
        if(command.action==desktop_input::PointerAction::increment || command.action==desktop_input::PointerAction::decrement) {
            const auto a=list_scroll_batch(transport_,frame_,menu_surface_,command,[&](const auto &step,int from) {
                return items_.scroll({at1_pointer::EventKind::move,double(step.x),double(step.y),items_presented_.frame,environment_.revision()},
                    step.action==desktop_input::PointerAction::increment?-1:1,items_presented_,b,ram,{pc,b.owner},from);
            });
            if(a.kind!=at1_pointer::ActionKind::focus) continue;
            if(!kernel::scroll_items_pointer_focus(c,pc,b.owner,a.ordinal,a.item_id)) { revoke(); return; }
            // Native setter may move the viewport. No click can reuse old rows,
            // and wheel navigation never turns into an item-use confirmation.
            items_.cancel();items_presented_valid_=false;transport_.clear();return;
        }
        const auto action = row_action(command, items_presented_, [&](auto event) {
            return items_.handle(event, items_presented_, b, ram, {pc, b.owner});
        });
        if(action.kind==at1_pointer::ActionKind::none) continue;
        if(!kernel::set_items_pointer_focus(c,pc,b.owner,action.ordinal,action.item_id)) { revoke(); return; }
        if (action.kind == at1_pointer::ActionKind::confirm) {
            items_pending_=true; items_pending_frame_=command.frame;
        }
        return;
    }
}
std::uint32_t Coordinator::selector_pressed(Cpu&c,std::span<std::uint8_t> ram,std::uint32_t original){return selector_operand(c,ram,original,false);}
std::uint32_t Coordinator::selector_cancel_pressed(Cpu&c,std::span<std::uint8_t> ram,std::uint32_t original){return selector_operand(c,ram,original,true);}
std::uint32_t Coordinator::battle_ring_read(Cpu&c,std::span<std::uint8_t> ram,std::uint32_t original,std::uint32_t pc){
    frame_boundary(ram);
    if(owner_!=Owner::battle||battle_identity_.stage!=at1_battle_pointer::Stage::command||!battle_pending_)return original;
    const bool held=pc==0x2b9dc0||pc==0x2b9ddc;
    const auto operand=battle_.ring_navigation_read(ram,battle_identity_,
        {pc,held?c.r[16].w[0]:c.r[4].w[0],c.r[29].w[0],held?u32(ram,c.r[29].w[0]+16):c.r[31].w[0]},
        {frame_,environment_.revision(),environment_.available(),true},original);
    if(battle_.wheel_pending())return operand;
    battle_pending_=false;
    if(operand!=original){battle_collected_valid_=battle_presented_valid_=false;battle_acked_.clear();transport_.clear();at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);}
    return operand;
}
std::uint32_t Coordinator::battle_navigation_pressed(Cpu&c,std::span<std::uint8_t> ram,std::uint32_t original,bool down){return selector_operand(c,ram,original,false,down?0x1e27d4u:0x1e2754u);}
std::uint32_t Coordinator::selector_operand(Cpu &c, std::span<std::uint8_t> ram, std::uint32_t original,bool cancelling,std::uint32_t navigation_pc) {
    frame_boundary(ram);
    if(navigation_pc&&owner_!=Owner::battle)return original;
    if(cancelling&&owner_!=Owner::battle&&owner_!=Owner::recipe&&owner_!=Owner::main_menu&&owner_!=Owner::shop&&owner_!=Owner::items_target&&owner_!=Owner::items_confirmation&&owner_!=Owner::items)return original;
    if (owner_ == Owner::title_extra) {
        const auto live = extra_binding(ram);
        const auto sp = c.r[29].w[0], widget = live.object + 1452, selector = widget + 28;
        if (!live.object || live != extra_navigation_ || !visible_geometry_ || !image_fresh(visible_geometry_->identity.source) ||
            std::uint64_t(sp) + 96 != live.object || c.r[4].w[0] != selector || c.r[16].w[0] != selector ||
            c.r[31].w[0] != 0x2bec6c || u32(ram, sp+16) != 0x2d42b4 || u32(ram, sp+40) != 0x13cd18) return original;
        auto author = std::static_pointer_cast<const MenuActions>(visible_geometry_->actions);
        const auto &popup = std::get<ExtraPopup>(author->data);
        desktop_input::PointerCommand command;
        if (original || native_pad_activity(ram)) {
            while (transport_.take(frame_,menu_surface_,command)) {}
            return original;
        }
        if (popup.binding != live || !transport_.take(frame_,menu_surface_,command) || !selects_row(command.action) ||
            u32(ram,widget+4) != unsigned(popup.rows[0].left) || u32(ram,widget+8) != unsigned(popup.rows[0].top) ||
            ram[widget+1070] != 128 || u32(ram,widget+1076) != 0x3f800000) return original;
        for (unsigned i=0; i<popup.rows.size(); ++i) {
            if (!visible_geometry_->bounds[i].contains(command.x,command.y)) continue;
            const auto flags = ram[selector+i];
            if (flags != popup.flags[i] || !(flags & 1)) return original;
            st16(selector+1030,static_cast<std::uint16_t>(i));
            return command.action == PointerAction::activate && (flags & 2) ? 0x2000u : original;
        }
        return original;
    }
    if (owner_==Owner::title) {
        const auto live=title_binding(ram);
        const auto sp=c.r[29].w[0], widget=c.r[4].w[0];
        if (!live.object || live!=title_navigation_ || !visible_geometry_ ||
            !image_fresh(visible_geometry_->identity.source) || std::uint64_t(sp)+96!=live.object ||
            c.r[31].w[0]!=0x2d3c0c || u32(ram,sp+8)!=0x2d3c0c || u32(ram,sp+32)!=0x13cd18 ||
            widget!=live.object+1348 || c.r[16].w[0]!=widget) return original;
        desktop_input::PointerCommand command;
        if (original || native_pad_activity(ram)) {
            while (transport_.take(frame_,menu_surface_,command)) {}
            return original;
        }
        if (!transport_.take(frame_,menu_surface_,command) ||
            (command.action!=desktop_input::PointerAction::hover && command.action!=desktop_input::PointerAction::activate)) return original;
        for(unsigned i=0;i<visible_geometry_->count;++i) {
            if(!visible_geometry_->bounds[i].contains(command.x,command.y)) continue;
            st16(widget+1030,static_cast<std::uint16_t>(i));
            return command.action==desktop_input::PointerAction::activate ? 0x2000u : original;
        }
        return original;
    }
    if(owner_==Owner::shop) {
        const bool cancel_pending=shop_confirm_pending_==-2||(shop_pending_&&shop_.cancel_pending());
        // Native input wins even if its confirm branch returns before the cancel read.
        if((shop_confirm_pending_!=-1||shop_pending_)&&(original||native_pad_activity(ram))){revoke();return original;}
        if(cancelling!=cancel_pending)return original;
        if(shop_confirm_pending_!=-1){
            const auto b=shop_confirmation_binding(ram);const auto sp=c.r[29].w[0];
            if(original||native_pad_activity(ram)){revoke();return original;}
            const int target=shop_confirm_pending_;shop_confirm_pending_=-1;
            const bool valid=b.active && b==shop_confirm_presented_.binding && shop_confirm_presented_valid_ && image_fresh(shop_confirm_presented_.frame) &&
                c.r[4].w[0]==b.owner+1076 && c.r[31].w[0]==0x2bec6c && std::uint64_t(sp)+96==b.stack && range(ram,sp,64) &&
                u32(ram,sp+16)==(b.phase==1?0x2dbfe8u:b.phase==7?0x2dc788u:0x2dd13cu) && u32(ram,sp+40)==0x13cd18 &&
                frame_>=pending_input_frame_ && frame_-pending_input_frame_<=2 &&
                at1_shop_pointer::confirmation_matches(ram,shop_confirm_presented_,target==-2?shop_confirm_presented_.selected:target);
            revoke();return valid?original|(target==-2?0x4000u:0x2000u):original;
        }
        if(!shop_pending_)return original;
        if(original||native_pad_activity(ram)){revoke();return original;}
        const auto b=shop_binding(ram);
        if(!b.active || !shop_presented_valid_ || !image_fresh(shop_presented_.frame) || frame_<shop_pending_frame_ || frame_-shop_pending_frame_>2){revoke();return original;}
        const auto result=shop_.pressed_read(ram,b,{cancelling?0x11e900u:0x11e870u,c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]},original);
        shop_pending_=false;shop_.cancel();shop_presented_valid_=false;transport_.clear();return result;
    }
    if(owner_==Owner::items_target){
        if(item_target_pending_==-1)return original;
        const auto b=item_target_.binding();const auto sp=c.r[29].w[0];
        if(original||native_pad_activity(ram)){revoke();return original;}
        if(cancelling!=(item_target_pending_==-2))return original;
        if(c.r[4].w[0]!=b.owner+44496||c.r[31].w[0]!=0x2c21ac||std::uint64_t(sp)+128!=b.owner)return original;
        const int target=item_target_pending_;item_target_pending_=-1;
        const bool valid=item_target_presented_valid_&&image_fresh(item_target_presented_.frame)&&frame_>=pending_input_frame_ && frame_-pending_input_frame_<=2&&
            u32(ram,sp+32)==(item_target_presented_.phase==1?0x328414u:0x328070u)&&u32(ram,sp+64)==0x13cd18&&u32(ram,sp+112)==0x328620&&
            at1_items_target::matches_after_focus(ram,item_target_presented_,target==-2?item_target_presented_.selected:target);
        revoke();return valid?original|(target==-2?0x4000u:0x2000u):original;
    }
    if(owner_==Owner::items_confirmation) {
        if(item_confirm_pending_==-1)return original;
        const auto b=items_.binding();const auto sp=c.r[29].w[0];
        if(original||native_pad_activity(ram)){revoke();return original;}
        if(cancelling!=(item_confirm_pending_==-2))return original;
        if(c.r[4].w[0]!=b.owner+28252||c.r[31].w[0]!=0x2bec6c||std::uint64_t(sp)+208!=b.owner)return original;
        const int target=item_confirm_pending_;item_confirm_pending_=-1;
        const bool valid=item_confirm_presented_valid_&&image_fresh(item_confirm_presented_.frame)&&frame_>=pending_input_frame_ && frame_-pending_input_frame_<=2&&
            u32(ram,sp+16)==0x2c5224&&u32(ram,sp+48)==0x13cd18&&
            at1_items_confirmation::matches_after_focus(ram,item_confirm_presented_,target==-2?item_confirm_presented_.selected:target);
        revoke();return valid ? original|(target==-2?0x4000u:0x2000u) : original;
    }
    if (owner_==Owner::items) {
        if(!items_pending_) return original;
        if(original || native_pad_activity(ram)) { revoke(); return original; }
        if(cancelling!=items_.cancel_pending())return original;
        // The category selector executes first in the same Items main update.
        // It must not consume the list's pending pulse. Only the authenticated
        // generic-list read is the one-shot consumer.
        const auto binding=items_.binding();
        if(c.r[4].w[0]!=binding.owner+2762 || c.r[31].w[0]!=0x1422b0 ||
           std::uint64_t(c.r[29].w[0])+128!=binding.owner) return original;
        items_pending_=false;
        if(!items_presented_valid_ || !image_fresh(items_presented_.frame) || (items_presented_.count==0&&(!item_tabs_presented_valid_||!at1_items_categories::matches(ram,item_tabs_presented_))) ||
           frame_<items_pending_frame_ || frame_-items_pending_frame_>2) { revoke(); return original; }
        const auto operand=items_.pressed_read(ram,items_.binding(),
            {cancelling?0x11e900u:0x11e870u,c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]},original);
        items_.cancel(); items_presented_valid_=false; transport_.clear();
        return operand;
    }
    if (owner_==Owner::battle) {
        if (!battle_pending_) return original;
        if(original || native_pad_activity(ram)){revoke();return original;}
        if(bool(navigation_pc)!=battle_.wheel_pending() || cancelling!=battle_.cancel_pending())return original;
        const auto operand=battle_.pressed_read(ram,battle_identity_,
            {navigation_pc?navigation_pc:(battle_identity_.stage==at1_battle_pointer::Stage::target ? (cancelling?0x1e2730u:0x1e2710u) : 0x11e870u),
             c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]},
            {frame_,environment_.revision(),environment_.available(),true},original);
        if(navigation_pc && battle_.wheel_pending())return operand;
        battle_pending_=false;
        if (operand!=original) {
            if(!navigation_pc)consumed_battle_=battle_identity_.generation;
            at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
            if(navigation_pc){
                // Selection moves within the same source-owned stage. Retire
                // pointer images/commands, not its authenticated keyboard lease.
                battle_.cancel();battle_collected_valid_=battle_presented_valid_=false;
                battle_acked_.clear();transport_.clear();return operand;
            }
        }
        revoke(); return operand;
    }
    if (owner_==Owner::recipe) {
        if (!recipe_pending_) return original;
        // Native confirm may return before the separate cancel read.
        if(original || native_pad_activity(ram)){revoke();return original;}
        if(cancelling!=recipe_.cancel_pending())return original;
        recipe_pending_=false;
        const auto b=recipe_.binding();
        if (!recipe_presented_valid_ || !image_fresh(recipe_presented_.frame) ||
            frame_<pending_input_frame_ || frame_-pending_input_frame_>2 ||
            c.r[19].w[0]!=b.owner || std::uint64_t(c.r[29].w[0])+64!=recipe_update_sp_) { revoke(); return original; }
        const auto operand=recipe_.pressed_read(ram,b,{cancelling?0x11e900u:0x11e870u,c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]},original);
        if (operand!=original) {
            consumed_recipe_=b.generation;
            at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
        }
        revoke(); return operand;
    }
    if (owner_==Owner::choice) {
        const auto binding=choice_.binding();
        if (!choice_presented_valid_ || c.r[4].w[0]!=choice_presented_.menu+28 ||
            consumed_choice_==binding.generation) return original;
        if (!(binding==choice_presented_.binding)) { revoke(); return original; }
        // Preserve the native edge/held navigation before touching focus. A
        // queued pointer command must not replace Cancel or replay afterwards.
        if (original || native_pad_activity(ram)) {
            choice_bridge_.cancel();
            desktop_input::PointerCommand discarded{};
            for(unsigned n=0;n!=16 && transport_.take(frame_,menu_surface_,discarded);++n) {}
            return original;
        }
        if (!image_fresh(choice_presented_.frame)) {
            choice_bridge_.cancel();choice_presented_valid_=false;transport_.clear();return original;
        }
        desktop_input::PointerCommand command{};
        for (unsigned n=0;n!=16 && transport_.take(frame_,menu_surface_,command);++n) {
            choice_bridge_.cancel();
            const auto action = row_action(command, choice_presented_, [&](auto event) {
                return choice_bridge_.handle(event, choice_presented_, binding, ram, c.r[4].w[0]);
            });
            if (action.kind==at1_pointer::ActionKind::confirm) {
                at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
                consumed_choice_=binding.generation; revoke(); return action.pressed_mask;
            }
        }
        return original;
    }
    const auto live=main_menu_binding();
    // A native edge must discard a queued cancel before an early confirm return.
    if (owner_==Owner::main_menu && (original || native_pad_activity(ram))) {
        main_cancel_pending_=false; main_cancel_image_={}; menu_.cancel();
        desktop_input::PointerCommand discarded{};
        for(unsigned n=0;n!=16 && transport_.take(frame_,menu_surface_,discarded);++n) {}
        return original;
    }
    if (owner_!=Owner::main_menu || !presented_valid_ || consumed_menu_==live.generation ||
        c.r[4].w[0]!=live.menu+28 || c.r[31].w[0]!=0x2bec6c ||
        std::uint64_t(c.r[29].w[0])+32!=live.menu || u32(ram,c.r[29].w[0]+16)!=0x2bf5b0) {
        main_cancel_pending_=false;main_cancel_image_={};return original;
    }
    if (!image_fresh(presented_.frame)) {
        // Retire only this obsolete click image. The separately authenticated
        // menu lifetime still owns a held keyboard direction and game repeat.
        main_cancel_pending_=false;menu_.cancel();presented_valid_=false;transport_.clear();return original;
    }
    const at1_crafting_pointer::SelectorCall cancel_call{0x11e830,c.r[4].w[0],c.r[29].w[0]+16,c.r[31].w[0]};
    if (cancelling) {
        if (!main_cancel_pending_) return original;
        const auto image=main_cancel_image_;main_cancel_pending_=false;
        const bool valid=frame_>=pending_input_frame_ && frame_-pending_input_frame_<=2 &&
            menu_.cancel_input({at1_pointer::EventKind::cancel,0,0,image.frame,environment_.revision()},image,live,ram,cancel_call);
        if(valid) consumed_menu_=live.generation;
        revoke();
        if(valid) at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
        return valid?0x4000u:original;
    }
    if(main_cancel_pending_) return original;
    desktop_input::PointerCommand command{};
    for (unsigned n=0;n!=16 && transport_.take(frame_,menu_surface_,command);++n) {
        menu_.cancel();
        if(command.action==desktop_input::PointerAction::cancel) {
            if(menu_.cancel_input({at1_pointer::EventKind::cancel,0,0,presented_.frame,environment_.revision()},presented_,live,ram,cancel_call)) {
                pending_input_frame_=command.frame;main_cancel_image_=presented_;main_cancel_pending_=true;transport_.clear();return original;
            }
            continue;
        }
        const auto action = row_action(command, presented_, [&](auto event) {
            return menu_.handle(event, presented_, live, ram, cancel_call);
        });
        if (action.kind==at1_pointer::ActionKind::confirm) {
            at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
            consumed_menu_=live.generation; revoke(); return action.pressed_mask;
        }
    }
    return original;
}
void Coordinator::before_draw(Cpu &c, std::span<const std::uint8_t> ram) {
    if (!enabled_)return;
    constexpr auto base=at1_dialogue_pointer::base;
    const auto record=c.r[17].w[0];
    // Only a source balloon can establish the context and geometry ticket.
    // A new frame or mailbox revocation can leave the previous owner set.
    const auto &ticket=::at1::presented_geometry::active;
    if (owner_!=Owner::dialogue || record!=dialogue_slot_+16 || collection_token_!=ps2::frame_count()+1 ||
        !ticket || ticket.identity.source!=collection_token_) {
        const auto index=u16(ram,base+2400);
        if(index<5) {
            const auto slot=base+index*at1_dialogue_pointer::stride;
            if(record==slot+16 && dialogue_.native_generation(slot))frame_boundary(ram);
        }
    }
    if (owner_==Owner::dialogue)dialogue_.before_draw(c,ram);
}
void Coordinator::after_draw(Cpu &c, std::span<const std::uint8_t> ram) {
    if (owner_==Owner::dialogue)dialogue_.after_draw(c,ram);
}
void Coordinator::finish_balloon(Cpu &c,std::uint32_t pc) {
    dialogue_.finish_balloon(c,pc);
}
bool Coordinator::native_lifetime(std::span<const std::uint8_t> ram, std::uint32_t pc, std::uint32_t slot) {
    if (!enabled_) return false;
    const bool result=dialogue_.native_lifetime(ram,pc,slot);

    frame_boundary(ram); return result;
}
std::uint32_t Coordinator::pressed_read(Cpu &c, std::span<const std::uint8_t> ram, std::uint32_t original) {
    frame_boundary(ram);
    return owner_==Owner::dialogue ? dialogue_.pressed_read(ram,0x13ebcc,c.r[15].w[0]-5584u,
                                                          c.r[4].w[0],frame_,original) : original;
}
void Coordinator::on_frame_submitted(std::span<const std::uint8_t> ram,std::uint64_t frame,
                                     bool viewport_matches,unsigned playout_ticks) {
    // system::vblank increments g_frames BEFORE on_vblank/post_present. Seal
    // the existing collection token FIRST; do not begin/reset the next interval.
    refresh(ram,false);
    if (presentation_.has_acknowledged())flush(ram);
    if (!enabled_ || !clock_ok(frame) || frame<=last_submitted_ || collection_token_!=frame) { revoke(); return; }

    last_submitted_=frame;
    const auto limit = input_receipt_base + std::min(playout_ticks, 1u);
    const bool pc=owner_==Owner::pc_page;
    if (pc) at1_system_menu::record_pointer_source(frame,environment_.revision(),viewport_matches);
    const bool image_can_recover=pc || bool(::at1::presented_geometry::active);
    auto *source = presentation_.submit(frame, limit, image_can_recover);
    if (source) collect_submission(*source, ram, viewport_matches);
    else if (image_can_recover && !pc) {
        // The render submission owns these actions once its source roster
        // has been sealed, even when all EE snapshot slots are occupied.
        Submitted image(frame);
        collect_submission(image,ram,viewport_matches);
    }
    shop_confirm_collected_valid_=false;quantity_collected_valid_=false;shop_collected_valid_=false;item_target_collected_valid_=item_confirm_collected_valid_=item_tabs_collected_valid_=items_collected_valid_=collected_valid_=choice_collected_valid_=recipe_collected_valid_=battle_collected_valid_=false;
    save_evidence_.clear_collected();equipment_collected_={};equipment_collected_frame_=0;title_evidence_.clear_collected();extra_evidence_.clear_collected();music_evidence_.clear_collected();movie_evidence_.clear_collected();gallery_evidence_.clear_collected();grathnode_evidence_.clear_collected();reyvateil_collected_={};reyvateil_collected_frame_=0;
    collection_token_=frame+1; dialogue_.begin_frame(collection_token_);
    if (!source && !image_can_recover) revoke();
}
void Coordinator::collect_submission(Submitted &s, std::span<const std::uint8_t> ram,
                                     bool viewport_matches) {
    const auto frame = s.frame;
    s.epoch=epoch_; s.owner=owner_;
    s.viewport_matches=viewport_matches;
    if (owner_ == Owner::field) {
        const auto field = field_.collected(ram,frame);
        if (viewport_matches && field.frame == frame && field_unblocked(ram)) s.data = field;
    } else if (owner_ == Owner::pc_page) {
        auto &pc = s.data.emplace<at1_system_menu::PointerSnapshot>();
        if (!at1_system_menu::pointer_collect(frame, environment_.revision(), pc)) s.data.emplace<std::monostate>();
    } else if (owner_ == Owner::music_hall) {
        if (music_evidence_.token()==frame && music_evidence_.collected().object && music_evidence_.collected()==music_binding(ram))
            s.data = music_evidence_.collected();
    } else if (owner_ == Owner::grathnode) {
        if (grathnode_evidence_.token()==frame && grathnode_evidence_.collected().source.object && grathnode_evidence_.collected()==grathnode_binding(ram))
            s.data = grathnode_evidence_.collected();
    } else if (owner_ == Owner::reyvateil) {
        if (reyvateil_collected_frame_==frame && reyvateil_collected_.source.object && reyvateil_collected_==reyvateil_binding(ram))
            s.data = reyvateil_collected_;
    } else if (owner_ == Owner::gallery) {
        if (gallery_evidence_.token()==frame && gallery_evidence_.collected().source.object && gallery_evidence_.collected()==gallery_binding(ram))
            s.data = gallery_evidence_.collected();
    } else if (owner_ == Owner::movie_theater) {
        if (movie_evidence_.token()==frame && movie_evidence_.collected().object && movie_evidence_.collected()==movie_binding(ram))
            s.data = movie_evidence_.collected();
    } else if (owner_ == Owner::title_extra) {
        if (extra_evidence_.token()==frame && extra_evidence_.collected().object && extra_evidence_.collected()==extra_binding(ram)) {
            if (extra_popup_.binding == extra_evidence_.collected()) s.emplace_menu<ExtraPopup>(extra_popup_);
            else s.data = extra_evidence_.collected();
        }
    } else if (owner_ == Owner::title) {
        if (title_evidence_.token()==frame && title_evidence_.collected().object && title_evidence_.collected()==title_binding(ram)) {
            if (title_collected_.rows[0].right>title_collected_.rows[0].left)
                s.emplace_menu<TitleActions>(title_collected_);
            else s.data=title_evidence_.collected();
        }
    } else if (owner_ == Owner::save_slots) {
        if (save_evidence_.token()==frame && save_evidence_.collected().object && save_evidence_.collected()==save_binding(ram))
            s.data = save_evidence_.collected();
    } else if (native_menu_spec(owner_) != nullptr) {
        if (equipment_collected_frame_ != frame || !equipment_collected_.object ||
            equipment_collected_ != keyboard_menu_binding(ram)) return;
        if (owner_ != Owner::shop) {
            s.data = equipment_collected_;
            return;
        }
        auto &ui = s.emplace_menu<ShopActions>();
        ui.equipment = equipment_collected_;
        ui.shop_valid=shop_collected_valid_ && shop_collected_.frame==frame && shop_collected_.binding==shop_binding(ram);
        if (ui.shop_valid) ui.shop=shop_collected_;
        ui.quantity_valid=quantity_collected_valid_ && quantity_collected_.frame==frame && quantity_collected_.binding==shop_quantity_binding(ram);
        if (ui.quantity_valid) ui.quantity=quantity_collected_;
        ui.shop_confirmation_valid=shop_confirm_collected_valid_ && shop_confirm_collected_.frame==frame && shop_confirm_collected_.binding==shop_confirmation_binding(ram);
        if (ui.shop_confirmation_valid) ui.shop_confirmation=shop_confirm_collected_;
    } else if (owner_ == Owner::main_menu) {
        if (collected_valid_ && collected_.frame==frame && consumed_menu_!=collected_.binding.generation)
            s.emplace_menu<at1_crafting_pointer::Snapshot>(collected_);
    } else if (owner_ == Owner::battle) {
        if (battle_collected_valid_ && battle_collected_.frame==frame && consumed_battle_!=battle_collected_.binding.generation)
            s.data = battle_collected_;
    } else if (owner_ == Owner::items_target) {
        if (item_target_collected_valid_ && item_target_collected_.frame==frame && at1_items_target::active(ram,item_target_.binding()))
            s.emplace_menu<at1_items_target::Snapshot>(item_target_collected_);
    } else if (owner_ == Owner::items_confirmation) {
        if (item_confirm_collected_valid_ && item_confirm_collected_.frame==frame && at1_items_confirmation::active(ram,items_.binding()))
            s.emplace_menu<at1_items_confirmation::Snapshot>(item_confirm_collected_);
    } else if (owner_ == Owner::items) {
        const bool list = items_collected_valid_ && items_collected_.frame==frame && items_.active(ram);
        const bool tabs = item_tabs_collected_valid_ && item_tabs_collected_.frame==frame && at1_items_categories::active(ram,items_.binding());
        if (!list && !tabs) return;
        auto &ui = s.emplace_menu<ItemsActions>();
        ui.items_list_valid = list;
        ui.items_tabs_valid = tabs;
        if (list) ui.items = items_collected_;
        if (tabs) {
            ui.item_tabs = item_tabs_collected_;
            if (!list) ui.items_empty_valid = items_.empty_snapshot(ram, frame, ui.item_tabs.viewport, ui.items);
        }
    } else if (owner_ == Owner::recipe) {
        if (recipe_collected_valid_ && recipe_collected_.frame==frame && consumed_recipe_!=recipe_collected_.binding.generation)
            s.emplace_menu<at1_recipe_pointer::Snapshot>(recipe_collected_);
    } else if (owner_ == Owner::choice) {
        if (choice_collected_valid_ && choice_collected_.frame==frame && consumed_choice_!=choice_collected_.binding.generation)
            s.emplace_menu<at1_pointer::Snapshot>(choice_collected_);
    } else if (owner_ == Owner::dialogue) {
        if (const auto *draw=dialogue_.completed(); draw && draw->frame==frame)
            s.emplace_menu<at1_dialogue_pointer::Snapshot>(*draw);
    }
    if (auto *actions = std::get_if<MenuActions>(&s.data)) {
        actions->viewport_matches=viewport_matches;
        publish_geometry(*actions);
    }
}
bool Coordinator::on_frame_presented(std::uint64_t frame, bool success, bool source_viewport_matches,
                                     std::uint32_t timeline, desktop_input::GeometryReceipt geometry) {
    return presentation_.acknowledge(frame, timeline, {success, source_viewport_matches, std::move(geometry)});
}
Coordinator &session() {
    static Coordinator coordinator(desktop_input::pointer_bridge(),at1_pointer::session(),at1_dialogue_pointer::session());
    return coordinator;
}
} // namespace ps2::at1_desktop_pointer











