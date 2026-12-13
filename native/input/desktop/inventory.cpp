// Capture recipe, Items and Shop pages and stage their checked pointer actions.
#include "coordinator.hpp"
#include "desktop_pointer.hpp"
#include "ps2/cpu.hpp"
#include "ps2/system.hpp"
#include "action_helpers.hpp"
#include "at1_widescreen.hpp"
#include "ps2/recipe_pointer_setter.hpp"
#include "ps2/items_category_setter.hpp"
#include "ps2/items_confirmation_setter.hpp"
#include "ps2/items_target_setter.hpp"
#include "at1_input_prompts.hpp"
#include <algorithm>
#include <type_traits>

namespace ps2::at1_desktop_pointer {
using namespace detail;

at1_shop_pointer::Binding Coordinator::shop_live_binding(KeyboardMenuBinding b) const {
    // The displayed geometry receipt authenticates aspect before an action.
    // A live Shop owner can supply that receipt in classic and wide layouts.
    if(owner_!=Owner::shop || framework_depth_<2 || !b.object)return {};
    return {b.object,framework_[framework_depth_-1].stack,b.phase,shop_id_,b.generation,b.scope,true};
}
at1_shop_pointer::Binding Coordinator::shop_binding(ShopWidget widget) const {
    // frame_boundary already authenticated the framework and its current phase.
    if (owner_!=Owner::shop || at1_shop_pointer::widget(shop_identity_.phase)!=widget) return {};
    return shop_identity_;
}

// The list setter runs on the original update path. Only a source selector
// read may consume the pending action. Each caller retains its own lifetime,
// stack checks and cancel policy.
void Coordinator::update_list(Cpu &c,SourceRam ram,unsigned pc,auto &list,const auto &image,bool &presented) {
    using Bridge=std::remove_reference_t<decltype(list)>;
    constexpr bool recipe=std::is_same_v<Bridge,at1_recipe_pointer::Bridge>;
    constexpr bool items=std::is_same_v<Bridge,at1_items_pointer::Bridge>;
    if (!presented || !image_fresh(image.frame) || native_pad_activity(ram)) {
        if constexpr (recipe) presented=false;
        else list.cancel();
        if constexpr (items) items_deferred_={};
        transport_.clear();
        return;
    }
    const auto b=list.binding();
    const auto sp=c.r[29].w[0],ra=c.r[31].w[0];
    const auto revision=environment_.revision();
    const at1_pointer::Update call{pc,recipe || items ? b.owner : c.r[4].w[0],sp,ra};
    const auto take=[&](desktop_input::PointerCommand &command) {
        if constexpr (items) {
            // The category hook may run before a click supersedes this hover.
            command=std::exchange(items_deferred_,{});
            if (command.generation && command.generation==menu_surface_ && input_fresh(command.frame) &&
                (command.action!=PointerAction::hover || command.gesture==transport_.hover_epoch())) return true;
        }
        return transport_.take(frame_,menu_surface_,command);
    };
    desktop_input::PointerCommand command{};
    for (unsigned n=0;n<16 && take(command);++n) {
        if (command.action==PointerAction::cancel) {
            if constexpr (recipe) {
                // Exact getter continuation and original 48-byte stage frame.
                if (c.r[17].w[0]!=b.owner+0x28000 || c.r[28].w[0]!=0xa7ea70 ||
                    (ra!=0x313154 && ra!=0x3132e4) || (sp&15) || sp<0xd27c90 ||
                    !ram.range(sp-32,80) || (sp-32<b.owner+0x2f630 && b.owner<sp+48) ||
                    ram.u32(sp+40)!=0x13cd18 || c.r[15].sd[0]!=image.selected) continue;
            } else if constexpr (items) {
                if (!image.count && (!item_tabs_presented_valid_ ||
                    !at1_items_categories::matches(ram,item_tabs_presented_))) {revoke();return;}
                if (c.r[16].w[0]!=b.owner+1524 || std::uint64_t(sp)+96!=b.owner || ra!=0x2c4ad0 ||
                    !ram.range(sp,84) || ram.u32(sp+32)!=0x13cd18 || ram.u32(sp+80)!=0x2c54b0) return;
            }
            if (!list.cancel_input({at1_pointer::EventKind::cancel,0,0,image.frame,revision},image,b,ram,call)) {
                if constexpr (recipe) continue;
                return;
            }
            if constexpr (recipe) transport_.clear();
        } else {
            const bool scrolling=command.action==PointerAction::increment || command.action==PointerAction::decrement;
            at1_pointer::ListAction action;
            if (scrolling) {
                const auto direction=[](PointerAction a){return a==PointerAction::increment ? -1 : 1;};
                at1_pointer::Event move{at1_pointer::EventKind::move,double(command.x),double(command.y),image.frame,revision};
                unsigned count=1;
                // A queued click or cancel is a barrier. Never apply it to shifted rows.
                action=list.scroll(move,direction(command.action),image,b,ram,call,[&](auto &e,int &step) {
                    desktop_input::PointerCommand next{};
                    if (count>=16 || !transport_.take(frame_,menu_surface_,next,true)) return false;
                    ++count;
                    e.x=next.x;
                    e.y=next.y;
                    step=direction(next.action);
                    return true;
                });
            } else {
                action=row_action(command,image,[&](auto event){return list.handle(event,image,b,ram,call);});
            }
            // The displayed selection can lag the last live hover.
            if (action.kind==at1_pointer::ActionKind::none ||
                (command.action==PointerAction::hover && ram.s16(action.widget+1088)==action.ordinal)) continue;
            kernel::ListFocus focus{pc,b.owner,action.ordinal,action.item_id,scrolling};
            if constexpr (!items && !recipe) focus.framework_stack=b.stack;
            if (!kernel::set_list_pointer_focus(c,focus)) {revoke();return;}
            if (scrolling) {
                list.cancel();
                presented=false;
                transport_.clear();
            }
        }
        if (list.pending()) {
            pending_input_frame_=command.frame;
            if constexpr (recipe) recipe_update_sp_=sp;
        }
        return;
    }
}

void Coordinator::recipe_observe(Cpu &c, at1_recipe_pointer::Seam seam, SourceRam ram) {
    using at1_recipe_pointer::Seam;
    if (!enabled_) return;
    constexpr std::uint32_t sites[][2]={{0x317488,0x0c0c5caf},{0x312ec8,0x27bdffe0},
        {0x313558,0x01c0102d},{0x317490,0x0040882d},{0x142338,0x27bdffb0},
        {0x117e68,0x1000045e},{0x142704,0xdfb00000},{0x3132e8,0x000f7840}};
    const auto index=static_cast<unsigned>(seam);
    if (index>=std::size(sites) || ram.u32(sites[index][0])!=sites[index][1]) { cancel(); return; }
    if (seam==Seam::allocation_ready || seam==Seam::allocation_retire)
        recipe_.lifetime(sites[index][0],c.r[16].w[0]);
    else if (seam==Seam::recipe_enter) recipe_.lifetime(0x312ec8,c.r[4].w[0]);
    else if (seam==Seam::recipe_return) {
        recipe_.lifetime(0x313558,c.r[19].w[0],c.r[14].sw[0]);
        recipe_.cancel(); // end of this evaluation, even -1
    }
    if(seam!=Seam::row_rendered && seam!=Seam::list_rendered)frame_boundary(ram);
    if (seam==Seam::row_rendered && (owner_==Owner::shop || owner_==Owner::items_confirmation)) {
        if (c.r[21].w[0]==0x417c90) confirm_.row(ram,c.r[29].w[0],c.r[21].w[0]);
        return;
    }
    if(owner_==Owner::shop) {
        const auto b=shop_binding(ShopWidget::list);
        // The end-of-draw seam deliberately skips frame_boundary.
        if (seam==Seam::list_rendered && b!=shop_live_binding(keyboard_menu_binding(ram))) return;
        const auto g=b.owner+2224,sp=c.r[29].w[0];
        if(!b.active)return;
        if(seam==Seam::list_begin && c.r[5].w[0]==g) {
            shop_collected_valid_=false;
            shop_.begin_draw(b,collection_token_,{0,0,65536,65536,environment_.revision()});
        } else if(seam==Seam::list_rendered && c.r[17].w[0]==g)
            shop_collected_valid_=shop_.finish_draw(ram,{0x142704,g,sp},shop_collected_);
        return;
    }
    const auto sp=c.r[29].w[0];
    const auto capture_list=[&](auto &list,auto &picture,bool &valid) {
        const auto widget=list.list_address();
        if (seam==Seam::list_begin && c.r[5].w[0]==widget) {
            valid=false;
            if(environment_.wide_layout())at1_widescreen::session().begin_list_capture();
            list.begin_draw(list.binding(),collection_token_,::at1::ui_coordinates::source::normalized_viewport(
                environment_.wide_layout(),environment_.revision()));
        } else if (seam==Seam::row_rendered && ram.range(sp,2288) &&
                   ram.u32(sp+2216)==0x1163f4 && ram.u32(sp+2232)==widget && ram.u32(sp+2256)==0x1425fc) {
            const bool captured=list.row_draw(ram,{0x117e68,sp,c.r[21].w[0]});
            // Only Items can draw a placeholder highlight without a target.
            if(!captured && owner_==Owner::items && items_.empty_active(ram))return;
            if(!captured || (environment_.wide_layout() && !at1_widescreen::session().consume_list_row(
                ram.u32(sp+1720),ram.u32(sp+1696),ram.u32(sp+1700),ram.u32(sp+1704),20*16)))
                ::at1::presented_geometry::reject();
        } else if (seam==Seam::list_rendered && c.r[17].w[0]==widget) {
            valid=list.finish_draw(ram,{0x142704,widget,sp},picture);
        }
    };
    if (owner_==Owner::items) {
        if(seam==Seam::row_rendered)for(unsigned i=0;i<8;++i) {
            const auto record=0x421260+48*(i<4?3+5*i:22+3*(i-4));
            if(c.r[21].w[0]==record) {
                const bool captured=item_tabs_.row(ram,sp,record);
                const bool packet=!environment_.wide_layout() || (ram.range(sp,1728) &&
                    at1_widescreen::session().consume_category_row(ram.u32(sp+1696),ram.u32(sp+1700),ram.u32(sp+1704)));
                if(!captured || !packet)::at1::presented_geometry::reject();
                return;
            }
        }
        capture_list(items_,items_collected_,items_collected_valid_);
        return;
    }
    if (owner_!=Owner::recipe) return;
    if (seam!=Seam::before_mapping) {
        capture_list(recipe_,recipe_collected_,recipe_collected_valid_);
        return;
    }
    const auto b=recipe_.binding();
    // A pending pulse belongs to ONE update evaluation, not the next frame.
    recipe_.cancel();
    if (consumed_recipe_==b.generation || c.r[19].w[0]!=b.owner) { revoke(); return; }
    update_list(c,ram,0x3132e8,recipe_,recipe_presented_,recipe_presented_valid_);
}
void Coordinator::items_target_observe(Cpu &c,std::uint32_t pc,SourceRam ram) {
    if(!enabled_)return;
    if(pc==0x11715c) {
        if(!ram.range(pc,4)||ram.u32(pc)!=0x100007a1){cancel();return;}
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
        if(ram.u32(pc)!=(pc==0x3285d8?0x00108400u:0x340cd6c0u)){cancel();return;}
        const auto parent=items_.binding();
        const bool intended=parent.active&&std::uint64_t(sp)+55072==parent.owner;
        if(!item_target_.lifetime(ram,parent,pc,sp)&&intended){cancel();return;}
    }
    if(pc!=0x11715c && pc!=0x2c1014 && pc!=0x2c22d4)frame_boundary(ram);
    if(owner_!=Owner::items_target)return;
    const auto b=item_target_.binding();
    if(pc==0x2c22a4){
        if(ram.u32(pc)!=0x27bdffe0){cancel();return;}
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
                descriptor-212,ram.u32(p+4),ram.u32(p+8),ram.u32(p+12),ram.u32(p+16))))
                ::at1::presented_geometry::reject();
        }
        return;
    }
    if(pc==0x2c1014){
        if(ram.u32(pc)!=0x0c044e2d){cancel();return;}
        if(environment_.wide_layout() && !at1_widescreen::session().seal_party_card(c))
            ::at1::presented_geometry::reject();
        return;
    }
    if(pc==0x2c22d4){
        if(ram.u32(pc)!=0xdfb00000){cancel();return;}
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
    if(ram.u32(pc)!=0x27bdffe0){cancel();return;}
    desktop_input::PointerCommand command{};
    if (!take_modal_input(ram, item_target_pending_, item_target_presented_valid_,
                          item_target_presented_.frame, command)) return;
    if(command.action==desktop_input::PointerAction::cancel){
        if((item_target_presented_.flags&0x400)&&c.r[4].w[0]==b.owner+1584&&c.r[16].w[0]==b.owner+1584&&c.r[17].w[0]==b.owner&&
           c.r[31].w[0]==(item_target_presented_.phase==1?0x328414u:0x328070u)&&std::uint64_t(sp)+80==b.owner&&ram.range(sp,80)&&
           ram.u32(sp+16)==0x13cd18&&ram.u32(sp+64)==0x328620&&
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
           ram.u32(sp+16)!=0x13cd18||ram.u32(sp+64)!=0x328620||
           !at1_items_target::matches_after_focus(ram,item_target_presented_,target)){revoke();return;}
    }else if(!kernel::select_items_target(c,b.owner,b.parent.owner,target)){revoke();return;}
    if(command.action == PointerAction::activate) item_target_pending_=target;
}
void Coordinator::shop_quantity_observe(Cpu &c,std::uint32_t pc,SourceRam ram) {
    if(!enabled_)return;
    const unsigned word=pc==0x30944c?0x27bdffe0u:pc==0x309578?0x0c044e2du:pc==0x11f7e4?0x27bdfff0u:pc==0x11fa74?0xdfbf0008u:0;
    if(!word||!ram.range(pc,4)||ram.u32(pc)!=word){cancel();return;}
    frame_boundary(ram);const auto sp=c.r[29].w[0];
    if(pc==0x11fa74){if(sp==quantity_stack_){quantity_operand_=quantity_stack_=0;}return;}
    const auto b=shop_binding(ShopWidget::quantity);if(!b.active)return;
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
       !ram.range(sp,48)||ram.u32(sp+16)!=(b.phase==6?0x2dc608u:0x2dcfbcu)||ram.u32(sp+40)!=0x13cd18)return;
    if(!quantity_presented_valid_||!image_fresh(quantity_presented_.frame)||
       native_pad_activity(ram)){transport_.clear();return;}
    desktop_input::PointerCommand command{};if(!transport_.take(frame_,menu_surface_,command))return;
    const int action=command.action==desktop_input::PointerAction::increment?1:command.action==desktop_input::PointerAction::decrement?-1:0;
    if(!action&&command.action!=desktop_input::PointerAction::activate&&command.action!=desktop_input::PointerAction::cancel)return;
    const auto direction=command.action==desktop_input::PointerAction::cancel ?
        (at1_shop_pointer::quantity_matches(ram,quantity_presented_)&&(ram.u32(b.owner+73408)&16)?0x4000u:0u):
        quantity_.direction(ram,quantity_presented_,command.x,command.y,action,environment_.revision());
    if(!direction)return;
    pending_input_frame_=command.frame;quantity_pending_=quantity_presented_;quantity_operand_=direction;quantity_stack_=sp-16;
    quantity_presented_valid_=false;transport_.clear();
}
std::uint32_t Coordinator::shop_quantity_pressed(Cpu&c,SourceRam ram,std::uint32_t original){
    if(!quantity_operand_)return original;
    frame_boundary(ram);const auto b=shop_binding(ShopWidget::quantity);const auto sp=c.r[29].w[0];
    if(original||native_pad_activity(ram)||!b.active||b!=quantity_pending_.binding||
       sp!=quantity_stack_||c.r[16].w[0]!=b.owner+73408||!ram.range(sp,64)||
       ram.u32(sp+8)!=0x309400||ram.u32(sp+32)!=(b.phase==6?0x2dc608u:0x2dcfbcu)||ram.u32(sp+56)!=0x13cd18||
       !input_fresh(pending_input_frame_)||!image_fresh(quantity_pending_.frame)||
       !at1_shop_pointer::quantity_matches(ram,quantity_pending_)){
        quantity_operand_=quantity_stack_=0;return original;
    }
    return quantity_operand_; // operand only; the original pad word is untouched
}
void Coordinator::shop_observe(Cpu &c,std::uint32_t pc,SourceRam ram) {
    if(!enabled_)return;
    if((pc!=0x2dc1f0 && pc!=0x2dcc9c)||!ram.range(pc,4)||ram.u32(pc)!=0x27bdfff0){cancel();return;}
    frame_boundary(ram);if(owner_!=Owner::shop)return;
    const auto b=shop_binding(ShopWidget::list);
    if (!b.active || !shop_.active(ram)) {shop_.cancel();return;}
    if (shop_.pending()) {
        if (!input_fresh(pending_input_frame_)) revoke();
        return;
    }
    update_list(c,ram,pc,shop_,shop_presented_,shop_presented_valid_);
}
void Coordinator::items_observe(Cpu &c, std::uint32_t pc, SourceRam ram) {
    if (!enabled_) return;
    const auto sp=c.r[29].w[0];
    if(pc==0x2c54a4 || pc==0x2c54bc) {
        // Full source unit and ELF are pinned by instrumentation. At runtime,
        // ready/retire must still be the original stack-owner continuation.
        if (ram.u32(pc)!=(pc==0x2c54a4 ? 0x03a0202du : 0x2e100001u)) { cancel(); return; }
        items_.lifetime(pc,sp);
    }
    frame_boundary(ram);
    if (owner_==Owner::shop || owner_==Owner::items_confirmation) {
        const auto shop=shop_binding(ShopWidget::confirmation);
        if (owner_==Owner::shop && !shop.active) return;
        const auto items=items_.binding();
        using at1_confirmation::Binding;
        const Binding binding=shop.active ? Binding{shop} : Binding{items};
        if (pc==0x2bec78) {
            if (ram.u32(pc)!=0x27bdffa0) {cancel();return;}
            confirm_collected_valid_=false;
            confirm_.begin(ram,binding,collection_token_,{0,0,65536,65536,environment_.revision()},c.r[5].w[0],c.r[31].w[0]);
            return;
        }
        if (pc==0x2bee10) {
            if (ram.u32(pc)!=0xdfb00010) {cancel();return;}
            confirm_collected_valid_=confirm_.finish(ram,sp,c.r[16].w[0],confirm_collected_);
            return;
        }
        if (pc!=0x2bec40) return;
        if (ram.u32(pc)!=0x27bdfff0) {cancel();return;}
        desktop_input::PointerCommand command{};
        const auto &image=confirm_presented_;
        if (!take_modal_input(ram,confirm_pending_,confirm_presented_valid_,image.frame,command)) return;
        const auto object=at1_confirmation::widget(binding);
        if (command.action==PointerAction::cancel) {
            if (!(image.selector_flags&0x400) || c.r[4].w[0]!=object ||
                c.r[16].w[0]!=(shop.active ? shop.owner : items.owner)) return;
            const bool caller=shop.active ?
                std::uint64_t(sp)+64==shop.stack && ram.range(sp,16) && ram.u32(sp+8)==0x13cd18 &&
                c.r[31].w[0]==at1_confirmation::update_return(shop) :
                c.r[31].w[0]==0x2c5224 && std::uint64_t(sp)+176==items.owner && ram.range(sp,176) &&
                ram.u32(sp+16)==0x13cd18 && (ram.u32(sp+64)==0x2c4f90 || ram.u32(sp+64)==0x2c5010) &&
                ram.u32(sp+112)==0x13cd18 && ram.u32(sp+160)==0x2c54b0;
            if (caller && at1_confirmation::matches(ram,image,image.selected)) confirm_pending_=-2;
            return;
        }
        if (!selects_row(command.action)) return;
        const int target=confirm_.hit(ram,binding,image,command.x,command.y,environment_.revision());
        if (target<0 || (command.action==PointerAction::hover && ram.s16(object+1058)==target)) return;
        const bool ok=shop.active ? kernel::select_shop_confirmation(c,shop.owner,shop.stack,target)
                                  : kernel::select_items_confirmation(c,items.owner,target);
        if (!ok) {revoke();return;}
        if (command.action==PointerAction::activate) confirm_pending_=target;
        return;
    }
    if(owner_!=Owner::items)return;
    const auto binding=items_.binding();
    if(pc==0x2c44cc) {
        if(ram.u32(pc)!=0x27bdffc0) {cancel();return;}
        item_tabs_collected_valid_=false;
        if(environment_.wide_layout())at1_widescreen::session().begin_category_capture();
        item_tabs_.begin(ram,binding,collection_token_,
            ::at1::ui_coordinates::source::normalized_viewport(environment_.wide_layout(),environment_.revision()),c.r[5].w[0],c.r[31].w[0]);return;
    }
    if(pc==0x2c479c) {
        if(ram.u32(pc)!=0xdfb00000) {cancel();return;}
        item_tabs_collected_valid_=item_tabs_.finish(ram,sp,c.r[19].w[0],item_tabs_collected_);return;
    }
    if(pc==0x2c4ad0) {
        if(ram.u32(pc)!=0x8e2f72f8) {cancel();return;}
        if(items_deferred_.generation||items_.pending()||!item_tabs_presented_valid_||!image_fresh(item_tabs_presented_.frame)||native_pad_activity(ram))return;
        desktop_input::PointerCommand command{};
        if(!transport_.take(frame_,menu_surface_,command))return;
        const int tab=selects_row(command.action)?
            item_tabs_.hit(ram,binding,item_tabs_presented_,command.x,command.y,environment_.revision()):-1;
        if(tab<0) {
            items_deferred_=command;
            return;
        }
        if(tab==item_tabs_presented_.selected)return;
        if(!kernel::select_items_category(c,binding.owner,tab)) {revoke();return;}
        // Original category rebuild is next. Retire old rows, not inventory data.
        revoke();return;
    }
    if(pc!=0x2c4ca8) return;
    if(ram.u32(pc)!=0x000f7840) { cancel(); return; }
    const auto b=items_.binding();
    if(c.r[17].w[0]!=b.owner || (!items_.active(ram)&&!items_.empty_active(ram))) { revoke(); return; }
    // The native generic selector runs before phase-zero mapping. A click
    // therefore survives exactly until the next selector evaluation, never
    // rewriting the global pad word or manufacturing an inventory ID.
    if (items_.pending()) {
        if (input_fresh(pending_input_frame_)) return;
        items_.cancel();
    }
    update_list(c,ram,pc,items_,items_presented_,items_presented_valid_);
}
} // namespace ps2::at1_desktop_pointer
