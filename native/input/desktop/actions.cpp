// Resolve modal selector reads from admitted presented images and pending input.
#include "coordinator.hpp"
#include "desktop_pointer.hpp"
#include "ps2/cpu.hpp"
#include "ps2/system.hpp"
#include "action_helpers.hpp"
#include "at1_guest_source_ram.hpp"
#include "ps2/recipe_pointer_setter.hpp"
#include "ps2/items_category_setter.hpp"
#include "ps2/items_confirmation_setter.hpp"
#include "ps2/items_target_setter.hpp"
#include "at1_input_prompts.hpp"
#include <algorithm>
#include <limits>

namespace ps2::at1_desktop_pointer {
using namespace detail;

bool Coordinator::take_modal_input(SourceRam ram, int &pending, bool presented,
                                   std::uint64_t picture, desktop_input::PointerCommand &command) {
    if (native_pad_activity(ram)) {
        pending = -1;
        transport_.clear();
        return false;
    }
    if (pending != -1) {
        if (!input_fresh(pending_input_frame_)) revoke();
        return false;
    }
    if (!presented || !image_fresh(picture) || !transport_.take(frame_, menu_surface_, command)) return false;
    pending_input_frame_ = command.frame;
    return true;
}
std::uint32_t Coordinator::commit_modal_input(int pending, bool valid, std::uint32_t original) {
    revoke();
    return valid ? original | (pending == -2 ? 0x4000u : 0x2000u) : original;
}

std::uint32_t Coordinator::selector_pressed(Cpu &c,std::span<std::uint8_t> ram,std::uint32_t original) {
    return selector_operand(c,ram,original,false);
}
std::uint32_t Coordinator::selector_cancel_pressed(Cpu &c,std::span<std::uint8_t> ram,std::uint32_t original) {
    return selector_operand(c,ram,original,true);
}
std::uint32_t Coordinator::selector_pressed(Cpu &c,std::uint32_t original) {
    return selector_operand(c,writable_guest_source_ram(),original,false);
}
std::uint32_t Coordinator::selector_cancel_pressed(Cpu &c,std::uint32_t original) {
    return selector_operand(c,writable_guest_source_ram(),original,true);
}

std::uint32_t Coordinator::selector_operand(Cpu &c,::at1::source_ui::WritableSourceRamView ram,
                                            std::uint32_t original,bool cancelling) {
    frame_boundary(ram);
    if(cancelling&&owner_!=Owner::battle&&owner_!=Owner::recipe&&owner_!=Owner::main_menu&&owner_!=Owner::shop&&owner_!=Owner::items_target&&owner_!=Owner::items_confirmation&&owner_!=Owner::items)return original;
    if (owner_ == Owner::title_extra) {
        const auto live = extra_binding(ram);
        const auto sp = c.r[29].w[0], widget = live.object + 1452, selector = widget + 28;
        if (!live.object || live != extra_navigation_ || !visible_geometry_ || !image_fresh(visible_geometry_->identity.source) ||
            std::uint64_t(sp) + 96 != live.object || c.r[4].w[0] != selector || c.r[16].w[0] != selector ||
            c.r[31].w[0] != 0x2bec6c || ram.u32(sp+16) != 0x2d42b4 || ram.u32(sp+40) != 0x13cd18) return original;
        auto author = std::static_pointer_cast<const MenuActions>(visible_geometry_->actions);
        const auto &popup = std::get<ExtraPopup>(author->data);
        desktop_input::PointerCommand command;
        if (original || native_pad_activity(ram)) {
            while (transport_.take(frame_,menu_surface_,command)) {}
            return original;
        }
        if (popup.binding != live || !transport_.take(frame_,menu_surface_,command) || !selects_row(command.action) ||
            ram.u32(widget+4) != unsigned(popup.rows[0].left) || ram.u32(widget+8) != unsigned(popup.rows[0].top) ||
            ram[widget+1070] != 128 || ram.u32(widget+1076) != 0x3f800000) return original;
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
            c.r[31].w[0]!=0x2d3c0c || ram.u32(sp+8)!=0x2d3c0c || ram.u32(sp+32)!=0x13cd18 ||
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
            const int target=shop_confirm_pending_;shop_confirm_pending_=-1;
            const bool valid=b.active && b==shop_confirm_presented_.binding && shop_confirm_presented_valid_ && image_fresh(shop_confirm_presented_.frame) &&
                c.r[4].w[0]==b.owner+1076 && c.r[31].w[0]==0x2bec6c && std::uint64_t(sp)+96==b.stack && ram.range(sp,64) &&
                ram.u32(sp+16)==(b.phase==1?0x2dbfe8u:b.phase==7?0x2dc788u:0x2dd13cu) && ram.u32(sp+40)==0x13cd18 &&
                input_fresh(pending_input_frame_) &&
                at1_shop_pointer::confirmation_matches(ram,shop_confirm_presented_,target==-2?shop_confirm_presented_.selected:target);
            return commit_modal_input(target, valid, original);
        }
        if(!shop_pending_)return original;
        const auto b=shop_binding(ram);
        if(!b.active || !shop_presented_valid_ || !image_fresh(shop_presented_.frame) || !input_fresh(shop_pending_frame_)){revoke();return original;}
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
        const bool valid=item_target_presented_valid_&&image_fresh(item_target_presented_.frame)&&input_fresh(pending_input_frame_)&&
            ram.u32(sp+32)==(item_target_presented_.phase==1?0x328414u:0x328070u)&&ram.u32(sp+64)==0x13cd18&&ram.u32(sp+112)==0x328620&&
            at1_items_target::matches_after_focus(ram,item_target_presented_,target==-2?item_target_presented_.selected:target);
        return commit_modal_input(target, valid, original);
    }
    if(owner_==Owner::items_confirmation) {
        if(item_confirm_pending_==-1)return original;
        const auto b=items_.binding();const auto sp=c.r[29].w[0];
        if(original||native_pad_activity(ram)){revoke();return original;}
        if(cancelling!=(item_confirm_pending_==-2))return original;
        if(c.r[4].w[0]!=b.owner+28252||c.r[31].w[0]!=0x2bec6c||std::uint64_t(sp)+208!=b.owner)return original;
        const int target=item_confirm_pending_;item_confirm_pending_=-1;
        const bool valid=item_confirm_presented_valid_&&image_fresh(item_confirm_presented_.frame)&&input_fresh(pending_input_frame_)&&
            ram.u32(sp+16)==0x2c5224&&ram.u32(sp+48)==0x13cd18&&
            at1_items_confirmation::matches_after_focus(ram,item_confirm_presented_,target==-2?item_confirm_presented_.selected:target);
        return commit_modal_input(target, valid, original);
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
           !input_fresh(items_pending_frame_)) { revoke(); return original; }
        const auto operand=items_.pressed_read(ram,items_.binding(),
            {cancelling?0x11e900u:0x11e870u,c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]},original);
        items_.cancel(); items_presented_valid_=false; transport_.clear();
        return operand;
    }
    if (owner_==Owner::battle) return battle_selector_operand(c,ram,original,cancelling,0);
    if (owner_==Owner::recipe) {
        if (!recipe_pending_) return original;
        // Native confirm may return before the separate cancel read.
        if(original || native_pad_activity(ram)){revoke();return original;}
        if(cancelling!=recipe_.cancel_pending())return original;
        recipe_pending_=false;
        const auto b=recipe_.binding();
        if (!recipe_presented_valid_ || !image_fresh(recipe_presented_.frame) ||
            !input_fresh(pending_input_frame_) ||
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
        std::uint64_t(c.r[29].w[0])+32!=live.menu || ram.u32(c.r[29].w[0]+16)!=0x2bf5b0) {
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
        const bool valid=input_fresh(pending_input_frame_) &&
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
} // namespace ps2::at1_desktop_pointer
