// Own the one modal lifetime, source timeline and original draw/input seams.
#include "coordinator.hpp"
#include "desktop_pointer.hpp"
#include "ps2/cpu.hpp"
#include "ps2/system.hpp"
#include "at1_battle_initiative.hpp"
#include "at1_guest_source_ram.hpp"
#include "at1_camera_projection.hpp"
#include "at1_source_menu_registry.hpp"
#include "at1_widescreen.hpp"
#include "at1_hud_source.hpp"
#include <algorithm>
#include <limits>

namespace ps2::at1_desktop_pointer {
Coordinator &session() {
    static Coordinator coordinator(desktop_input::pointer_bridge(),at1_dialogue_pointer::session());
    return coordinator;
}

using ::at1::source_ui::native_menu_spec;

Coordinator::Coordinator(desktop_input::PointerBridge &t, at1_dialogue_pointer::Bridge &d)
    : transport_(t), dialogue_(d) {}
bool Coordinator::bind_cold_boot(std::string_view hash) {
    if (attempted_) { cancel(); return false; }
    attempted_=true;
    enabled_=hash==at1_pointer::retail_sha256;
    dialogue_.bind_boot(hash);
    dialogue_.attach(&transport_);
    menu_=at1_crafting_pointer::Bridge(hash);
    choice_bridge_=at1_pointer::Bridge(hash);
    item_target_=at1_items_target::Bridge(hash);
    item_confirm_=at1_items_confirmation::Bridge(hash);
    item_tabs_=at1_items_categories::Bridge(hash);
    shop_confirm_=at1_shop_pointer::ConfirmationBridge(hash);
    quantity_=at1_shop_pointer::QuantityBridge(hash);
    shop_=at1_shop_pointer::Bridge(hash);
    items_=at1_items_pointer::Bridge(hash);
    recipe_=at1_recipe_pointer::Bridge(hash);
    battle_=at1_battle_pointer::Bridge(hash);
    field_enabled_=enabled_;
    return enabled_;
}
bool Coordinator::serial(std::uint64_t &v) {
    if (v==std::numeric_limits<std::uint64_t>::max()) { cancel(); return false; }
    ++v; return true;
}
void Coordinator::revoke_presented(bool end_collection) {
    visible_geometry_.reset();
    // Retiring one image leaves the next draw and immutable submission available.
    if (!end_collection || owner_ != Owner::none) transport_.clear();
    at1_system_menu::navigation_revoke();
    at1_system_menu::pointer_revoke();
    pc_presented_generation_=0;
    title_navigation_={}; extra_navigation_={}; music_.navigation={}; movie_.navigation={};
    items_navigation_={}; main_navigation_={}; choice_navigation_={}; recipe_navigation_={};
    battle_navigation_={}; save_navigation_={}; equipment_navigation_={};
    grathnode_navigation_={}; reyvateil_navigation_={}; gallery_navigation_={};
    main_cancel_pending_=false; main_cancel_image_={}; menu_.cancel(); presented_valid_=false;
    item_target_presented_valid_=item_confirm_presented_valid_=item_tabs_presented_valid_=false;
    item_target_pending_=item_confirm_pending_=-1; items_deferred_={};
    shop_confirm_presented_valid_=quantity_presented_valid_=shop_presented_valid_=false;
    shop_confirm_pending_=-1; quantity_operand_=quantity_stack_=0; shop_pending_=false;
    items_presented_valid_=items_pending_=recipe_presented_valid_=recipe_pending_=false;
    recipe_update_sp_=0;
    hovered_command_=-1;
    battle_presented_valid_=battle_pending_=false; battle_acked_.clear();
    choice_bridge_.cancel(); choice_presented_valid_=false;

    if (!end_collection) {
        dialogue_.revoke_presented();
        shop_.cancel_actions(); items_.cancel_actions(); recipe_.cancel_actions(); battle_.cancel();
        return;
    }
    dialogue_.deactivate();
    item_target_.cancel(); item_confirm_.cancel(); item_tabs_.cancel();
    shop_confirm_.cancel(); quantity_.cancel(); shop_.cancel(); items_.cancel(); recipe_.cancel(); battle_.reset();
    shop_confirm_collected_valid_=quantity_collected_valid_=shop_collected_valid_=false;
    item_target_collected_valid_=item_confirm_collected_valid_=item_tabs_collected_valid_=false;
    items_collected_valid_=collected_valid_=choice_collected_valid_=false;
    recipe_collected_valid_=battle_collected_valid_=false;
    collected_={}; presented_={};
}
void Coordinator::revoke() {
    geometry_author_.reset(); geometry_actions_revision_=0;
    ::at1::presented_geometry::cancel();
    field_.reset();
    revoke_presented(true);
    title_evidence_.revoke(); extra_evidence_.revoke(); music_.evidence.revoke();
    movie_.evidence.revoke(); save_evidence_.revoke();
    equipment_collected_={}; equipment_collected_frame_=0; equipment_draw_scope_=0; equipment_draw_binding_={};
    presentation_.clear_pending();
    grathnode_evidence_.clear_candidate();
    reyvateil_draw_={}; reyvateil_image_entered_=reyvateil_image_complete_=false;
    gallery_evidence_.clear_candidate(); gallery_image_entered_=gallery_image_complete_=gallery_overlay_complete_=false;
}
void Coordinator::handoff(Owner next) {
    if (next==owner_) return;
    revoke(); owner_=next;
    if (!serial(epoch_)) return;
    dialogue_slot_=0; dialogue_generation_=0;
}
void Coordinator::reset_lifetimes() {
    revoke(); item_target_.reset(); owner_=Owner::none;
    choice_.reset();
    // No host input/geometry from the abandoned guest RAM timeline survives.
    transport_.clear(); desktop_input::keyboard_navigation().revoke();
    at1_system_menu::reset_pointer_timeline();
    shop_.bind({});shop_identity_={};
    items_.reset(); items_identity_={};
    menus_={}; menu_depth_=0; recipe_.reset(); recipe_identity_={};
    save_ready_=false;save_object_=save_global_=save_entry_stack_=save_loop_stack_=save_caller_=0;save_title_scope_=0;
    title_session_.reset();
    reset_extra();
    framework_={};framework_depth_=0;equipment_object_=equipment_entry_stack_=0;equipment_ready_=false;
    battle_identity_={}; battle_setup_sp_=battle_setup_owner_=battle_turn_=0;
}
void Coordinator::cancel() {
    enabled_=field_enabled_=false;
    reset_lifetimes();
    dialogue_.bind_boot({});
}
void Coordinator::reset_timeline(std::uint32_t timeline) {
    reset_lifetimes();
    transport_.reset_scene_timeline(timeline);
    presentation_.reset_timeline(timeline);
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

void Coordinator::begin_collection(std::uint64_t token) {
    collection_token_ = token;
    dialogue_.begin_frame(token);
    shop_confirm_collected_valid_ = quantity_collected_valid_ = shop_collected_valid_ = false;
    item_target_collected_valid_ = item_confirm_collected_valid_ = item_tabs_collected_valid_ = false;
    items_collected_valid_ = collected_valid_ = choice_collected_valid_ = false;
    recipe_collected_valid_ = battle_collected_valid_ = false;
    equipment_collected_ = {};
    equipment_collected_frame_ = 0;
    reyvateil_collected_ = {};
    reyvateil_collected_frame_ = 0;
    save_evidence_.clear_collected();
    title_evidence_.clear_collected();
    extra_evidence_.clear_collected();
    extra_popup_={};
    music_.evidence.clear_collected();
    movie_.evidence.clear_collected();
    gallery_evidence_.clear_collected();
    grathnode_evidence_.clear_collected();
}
void Coordinator::refresh(SourceRam ram, bool start_collection) {
    if (!enabled_)return;
    const auto env=transport_.source_environment();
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
    if (start_collection && collection_token_ != frame + 1) begin_collection(frame + 1);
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
    const auto battle_owner=ram.u32(0x863dd0);
    const bool in_battle=ram.range(battle_owner,0x1b2ba0) && !(battle_owner&15);
    const auto b=battle_identity_;
    if (b.owner && (!in_battle || battle_owner!=b.owner ||
        (b.active && (!ram.range(b.actor,35904) || !ram[b.actor+35817] ||
         ram.u32(b.actor+32)!=0 || ram.u32(b.actor+36)!=battle_turn_ ||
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
        else if(music_.frame.ready && (music=media_binding(ram,music_)).object)next=Owner::music_hall;
        else if(movie_.frame.ready && (movie=media_binding(ram,movie_)).object)next=Owner::movie_theater;
        else if(gallery_frame_.ready && (gallery=gallery_binding(ram)).source.object)next=Owner::gallery;
        else if(grathnode_frame_.ready && (grathnode=grathnode_binding(ram)).source.object)next=Owner::grathnode;
        else if(reyvateil_frame_.ready && (reyvateil=reyvateil_binding(ram)).source.object)next=Owner::reyvateil;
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
        if (choice.generation && choice.group>=0 && ram.range(choice.descriptor,1111) &&
            ram[choice.descriptor+1110]==1) next=Owner::choice;
        else {
            constexpr auto b=at1_dialogue_pointer::base;
            const auto index=ram.u16(b+2400);
            if (index<5 && ram.range(b,2420) && ram.u16(b+2402)==0 &&
                ram[b+2410]==1 && ram[b+2415]==0) {
                slot=b+index*at1_dialogue_pointer::stride;
                generation=dialogue_.native_generation(slot);
                if (generation && ram.u16(slot)!=0xffff && ram[slot+18]==0 &&
                    ram[slot+19]==0 && ram.u16(slot+28)==100) next=Owner::dialogue;
            }
        }
    }
    if(next==Owner::none && field_unblocked(ram) && field_.eligible(ram,collection_token_))next=Owner::field;
    handoff(next);
    if(next==Owner::none&&environment_.wide_layout())return;
    const auto shop=shop_live_binding(equipment);
    if(shop!=shop_identity_) {revoke();serial(epoch_);shop_identity_=shop;}
    shop_.bind(shop);
    auto &keyboard=desktop_input::keyboard_navigation();
    const auto renew=[&](auto &published,const auto &live) {
        if (published==live && keyboard.active(frame_,env)) keyboard.publish(frame_,environment_.revision());
        else {published={};keyboard.revoke();}
    };
    if (next==Owner::music_hall && music_.navigation.generation) renew(music_.navigation,music);
    if (next==Owner::grathnode && grathnode_navigation_.source.generation) renew(grathnode_navigation_,grathnode);
    if (next==Owner::reyvateil && reyvateil_navigation_.source.generation) renew(reyvateil_navigation_,reyvateil);
    if (next==Owner::gallery && gallery_navigation_.source.generation) renew(gallery_navigation_,gallery);
    if (next==Owner::movie_theater && movie_.navigation.generation) renew(movie_.navigation,movie);
    if (next==Owner::title_extra && extra_navigation_.generation) renew(extra_navigation_,extra);
    if(next==Owner::title && title_navigation_.generation) {
        if(title_navigation_!=title) {
            title_navigation_={};desktop_input::keyboard_navigation().revoke();
            transport_.clear();visible_geometry_.reset();
        } else if(desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
    }
    if (next==Owner::save_slots && save_navigation_.generation) renew(save_navigation_,save);
    if (next==Owner::main_menu && main_navigation_.generation) renew(main_navigation_,main_menu_binding());
    if (next==Owner::choice && choice_navigation_.generation) renew(choice_navigation_,choice);
    if ((next==Owner::items||next==Owner::items_confirmation||next==Owner::items_target) && items_navigation_.generation) renew(items_navigation_,items);
    if (next==Owner::recipe && recipe_navigation_.generation) renew(recipe_navigation_,recipe);
    if (next==Owner::battle && battle_navigation_.generation) renew(battle_navigation_,battle_identity_);
    if ((native_menu_spec(next)!=nullptr) && equipment_navigation_.generation) renew(equipment_navigation_,equipment);
    if (next==Owner::dialogue) {
        if (slot!=dialogue_slot_ || generation!=dialogue_generation_) {
            revoke(); serial(epoch_);
            dialogue_slot_=slot; dialogue_generation_=generation;
        }
        const auto x_scale=environment_.wide_layout() ? ::at1::camera::active_x_scale() : ::at1::camera::classic_x_scale;
        dialogue_.set_context({slot,generation,epoch_,environment_.revision(),true,x_scale});
    } else dialogue_.set_context({});
    const bool geometry=next==Owner::title || next==Owner::title_extra || next==Owner::reyvateil || next==Owner::shop || next==Owner::choice || next==Owner::main_menu ||
        next==Owner::items || next==Owner::items_confirmation || next==Owner::items_target ||
        next==Owner::recipe || next==Owner::dialogue;
    if (geometry) ::at1::presented_geometry::begin({collection_token_,epoch_,environment_.revision(),0,std::uint32_t(next)},
        ::at1::hud_source::epoch.load(std::memory_order_acquire));
    else ::at1::presented_geometry::cancel();
}

void Coordinator::frame_boundary(SourceRam ram) {
    refresh(ram);
    if (presentation_.has_acknowledged())flush(ram);
}

void Coordinator::before_instruction(Cpu &c, std::uint32_t pc, SourceRam ram) {
    if (!enabled_) return;
    if(pc==0x2bec78||pc==0x2bec40){items_observe(c,pc,ram);return;}
    if(pc==0x2bee10)items_observe(c,pc,ram);
    else {
        menu_lifetime(c,pc,ram);
        choice_.before_instruction(c,pc,ram);
        frame_boundary(ram);
    }
    if (pc==0x2bee10 && (owner_==Owner::title_extra || owner_==Owner::reyvateil)) capture_extra_popup(c, ram);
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

void Coordinator::before_draw(Cpu &c, SourceRam ram) {
    if (!enabled_)return;
    constexpr auto base=at1_dialogue_pointer::base;
    const auto record=c.r[17].w[0];
    // Only a source balloon can establish the context and geometry ticket.
    // A new frame or mailbox revocation can leave the previous owner set.
    const auto &ticket=::at1::presented_geometry::active;
    if (owner_!=Owner::dialogue || record!=dialogue_slot_+16 || collection_token_!=ps2::frame_count()+1 ||
        !ticket || ticket.identity.source!=collection_token_) {
        const auto index=ram.u16(base+2400);
        if(index<5) {
            const auto slot=base+index*at1_dialogue_pointer::stride;
            if(record==slot+16 && dialogue_.native_generation(slot))frame_boundary(ram);
        }
    }
    if (owner_==Owner::dialogue)dialogue_.before_draw(c,ram);
}
void Coordinator::after_draw(Cpu &c, SourceRam ram) {
    if (owner_==Owner::dialogue)dialogue_.after_draw(c,ram);
}
void Coordinator::finish_balloon(Cpu &c,std::uint32_t pc) {
    dialogue_.finish_balloon(c,pc);
}
bool Coordinator::native_lifetime(SourceRam ram, std::uint32_t pc, std::uint32_t slot) {
    if (!enabled_) return false;
    const bool result=dialogue_.native_lifetime(ram,pc,slot);

    frame_boundary(ram); return result;
}
std::uint32_t Coordinator::pressed_read(Cpu &c, SourceRam ram, std::uint32_t original) {
    frame_boundary(ram);
    return owner_==Owner::dialogue ? dialogue_.pressed_read(ram,0x13ebcc,c.r[15].w[0]-5584u,
                                                          c.r[4].w[0],frame_,original) : original;
}
} // namespace ps2::at1_desktop_pointer
