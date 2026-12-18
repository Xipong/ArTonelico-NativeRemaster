// Collect battle targets/commands and commit through the original selector.
#include "coordinator.hpp"
#include "desktop_pointer.hpp"
#include "ps2/cpu.hpp"
#include "ps2/system.hpp"
#include "action_helpers.hpp"
#include "at1_battle_initiative.hpp"
#include "ps2/battle_pointer_setter.hpp"
#include "at1_input_prompts.hpp"
#include <algorithm>
#include <limits>

namespace ps2::at1_desktop_pointer {
using namespace detail;

// Only the matching completed output may return a battle map. The scene
// journal can legitimately lead presentation by much more than a few ticks.
// The action itself still expires on the normal two-tick input clock.
void Coordinator::present_battle(const BattleReceipt &receipt,std::uint64_t frame,bool viewport_matches) {
    if (frame<=battle_barrier_) return;
    if (!receipt || receipt->frame!=frame || frame>frame_ ||
        receipt->owner_epoch!=epoch_ || receipt->viewport.revision!=environment_.revision() ||
        receipt->binding!=battle_identity_ || consumed_battle_==receipt->binding.generation) {
        retire_battle_input(false);
        return;
    }
    const bool pointer=viewport_matches && receipt->viewport_matches;
    if (!pointer || !battle_presented_valid_ ||
        !at1_battle_pointer::same_identity_surface(battle_presented_,*receipt)) {
        retire_battle_input(false);
        if (!serial(menu_surface_)) return;
    }
    battle_presented_=*receipt;
    battle_presented_valid_=pointer;
    if (pointer) {
        battle_acked_.remember({receipt,frame_});
        const bool target=receipt->binding.stage==at1_battle_pointer::Stage::target;
        desktop_input::Surface surface{desktop_input::SurfaceKind::menu,menu_surface_,frame,false,target,true};
        surface.scene_pointer=target ? desktop_input::ScenePointer::battle_targets : desktop_input::ScenePointer::battle_commands;
        publish_surface(surface);
    }
    navigation_=live_navigation_;
    desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
}

// A completed navigation may still have pre-navigation pictures in flight.
// Retire them without tearing down the authenticated stage or keyboard lease.
void Coordinator::retire_battle_input(bool navigation) {
    if (navigation) {
        battle_barrier_=frame_;
        // The current interval may also contain a pre-navigation draw
        // which has not been submitted yet. A new draw may start right away.
        battle_collected_valid_=false;
        battle_.reset();
    } else {
        battle_.cancel();
    }
    hovered_command_=-1;
    battle_pending_=battle_presented_valid_=false;
    battle_acked_.clear();
    transport_.clear();
}

at1_battle_pointer::Environment Coordinator::battle_environment() const {
    return {frame_,environment_.revision(),environment_.available(),owner_==Owner::battle,pending_input_frame_};
}

const at1_battle_pointer::Snapshot *Coordinator::battle_image(const desktop_input::PointerCommand &command) {
    const auto *shown=battle_acked_.find([&](const ShownBattle &s) {
        return s.image && s.image->frame==command.presented_frame && s.image->binding==battle_identity_;
    });
    // A held picture remains usable. A replaced one gets only the existing
    // short history, measured from its ACK. Never substitute newer geometry.
    if (!shown || (!input_fresh(shown->admitted_at) && transport_.displayed_source()!=command.presented_frame))
        return nullptr;
    pending_input_frame_=command.frame;
    return shown->image.get();
}

void Coordinator::battle_body_draw(const at1_battle_pointer::BodyDraw &draw, SourceRam ram) {
    if (enabled_ && owner_==Owner::battle && battle_identity_.stage==at1_battle_pointer::Stage::target)
        battle_.body_draw(ram,draw);
}

bool Coordinator::battle_icon_hovered(unsigned stack,unsigned primitive,SourceRam ram) {
    return hovered_command_>=0 && battle_.highlights(ram,stack,primitive,hovered_command_);
}

void Coordinator::battle_primitive_draw(const at1_battle_pointer::PrimitiveDraw &draw, SourceRam ram) {
    if(enabled_ && owner_==Owner::battle && battle_identity_.stage==at1_battle_pointer::Stage::command)
        battle_.primitive_draw(ram,draw);
}

void Coordinator::battle_observe(Cpu &c, at1_battle_pointer::Seam seam, SourceRam ram) {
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
    if (index>=std::size(sites) || ram.u32(sites[index][0])!=sites[index][1]) { cancel(); return; }
    if (seam==Seam::command_enter) {
        revoke(); owner_=Owner::none; serial(epoch_);
        battle_identity_={}; battle_setup_sp_=battle_setup_owner_=0;
        const auto b=c.r[4].w[0];
        // Actual stage4 dispatcher -> setup, before the 96-byte prologue.
        // Entry token is consumed by ready; an address/settled bytes are no birth.
        if (ram.range(b,0x1b2ba0) && !(b&15) && ram.u32(0x863dd0)==b &&
            c.r[16].w[0]==b && c.r[17].w[0]==4 && c.r[31].w[0]==0x1cf830 &&
            !(sp&15) && sp>=96 && ram.range(sp-96,144) && ram.u32(sp+40)==0x1e1214) {
            battle_setup_sp_=sp-96; battle_setup_owner_=b;
        }
    } else if (seam==Seam::command_ready) {
        const auto b=c.r[19].w[0], a=c.r[18].w[0];
        const bool ready=battle_setup_sp_ && sp==battle_setup_sp_ && b==battle_setup_owner_ &&
            ram.range(b,0x1b2ba0) && ram.u32(0x863dd0)==b &&
            ram.u32(sp+88)==0x1cf830 && ram.u32(sp+136)==0x1e1214 &&
            a>=b+0xdfee0 && (a-b-0xdfee0)%35904==0 && (a-b-0xdfee0)/35904<23 &&
            ram.range(a,35904) && ram[a+35817] && ram.u32(a+32)==0 &&
            ram.u32(a+36)==std::uint32_t(at1_battle_initiative::encounter.acting(b));
        battle_setup_sp_=battle_setup_owner_=0;
        revoke(); owner_=Owner::none; serial(epoch_);
        battle_identity_={};
        if (ready && serial(battle_serial_)) {
            battle_identity_={b,a,battle_serial_,bp::Stage::command,true};
            battle_turn_=ram.u32(a+36);
        }
    } else if (seam==Seam::command_return) {
        // End of EVERY evaluation (-1 included). Only a real setup can rearm
        // after a non-loop return; native cancel remains the original consumer.
        battle_.cancel(); battle_pending_=false;
        if (battle_identity_.active && (c.r[18].w[0]!=battle_identity_.owner ||
            ram.u32(sp+32)!=0x1cf874 || c.r[19].sw[0]!=-1)) {
            revoke(); battle_identity_.active=false; battle_identity_.stage=bp::Stage::unsupported;
        }
    } else if (seam==Seam::target_enter) {
        revoke(); owner_=Owner::none; serial(epoch_);
        battle_identity_={}; battle_setup_sp_=battle_setup_owner_=0;
        const auto b=c.r[4].w[0];
        if (ram.range(b,0x1b2ba0) && !(b&15) && ram.u32(0x863dd0)==b &&
            c.r[16].w[0]==b && c.r[17].w[0]==6 && c.r[31].w[0]==0x1cf830 &&
            !(sp&15) && sp>=48 && ram.range(sp-48,96) && ram.u32(sp+40)==0x1d12d8) {
            battle_setup_sp_=sp-48; battle_setup_owner_=b;
        }
    } else if (seam==Seam::target_ready) {
        const auto b=c.r[18].w[0]; unsigned actor=0;
        const bool ready=battle_setup_sp_ && sp==battle_setup_sp_ && b==battle_setup_owner_ &&
            ram.range(b,0x1b2ba0) && ram.u32(0x863dd0)==b &&
            ram.u32(sp+40)==0x1cf830 && ram.u32(sp+88)==0x1d12d8;
        if (ready) for (unsigned slot=0;slot<23;++slot) {
            const auto a=b+0xdfee0+slot*35904;
            if (ram[a+35817] && ram.u32(a+32)==0 &&
                ram.u32(a+36)==std::uint32_t(at1_battle_initiative::encounter.acting(b))) {
                if (actor) { actor=0; break; } actor=a;
            }
        }
        battle_setup_sp_=battle_setup_owner_=0;
        revoke(); owner_=Owner::none; serial(epoch_); battle_identity_={};
        if (actor && serial(battle_serial_)) {
            battle_identity_={b,actor,battle_serial_,bp::Stage::target,true};
            battle_turn_=ram.u32(actor+36);
        }
    } else if (seam==Seam::target_return) {
        battle_.cancel(); battle_pending_=false;
        if (battle_identity_.active && (c.r[20].w[0]!=battle_identity_.owner ||
            ram.u32(sp+40)!=0x1cf874 || c.r[2].sw[0]!=-1)) {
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
    if ((seam==Seam::before_ring_navigation || seam==Seam::before_selector ||
         seam==Seam::before_target_selector) && native_pad_activity(ram)) {
        retire_battle_input(true);
        return;
    }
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
        if(hovered_command_>=0 && (!battle_presented_valid_ || native_pad_activity(ram) ||
            battle_hover_epoch_!=transport_.hover_epoch())) hovered_command_=-1;
        if (c.r[5].w[0]==w) battle_.begin_draw(ram,b,collection_token_,
            ::at1::ui_coordinates::source::normalized_viewport(environment_.wide_layout(),environment_.revision()));
        else battle_.reset();
    } else if (seam==Seam::icon_enter) {
        battle_.icon_enter(ram,{0x2ba288,c.r[5].w[0],c.r[6].w[0],sp,c.r[31].w[0]});
    } else if (seam==Seam::label_drawn && b.stage==bp::Stage::command && c.r[17].w[0]==w && ram.u32(sp+24)==0x1cf1d0) {
        battle_.label_draw(ram,{0x2ba510,c.r[17].w[0],sp,c.r[31].w[0],c.r[16].w[0]});
        // Seal after the label. A refused label does not erase drawn icons.
        battle_collected_valid_=battle_.finish_draw(ram,b,battle_collected_);
    } else if(seam==Seam::before_ring_navigation && b.stage==bp::Stage::command) {
        battle_.cancel();battle_pending_=false;
        if(!battle_presented_valid_||consumed_battle_==b.generation)return;
        desktop_input::PointerCommand command{};
        if(!transport_.take(frame_,menu_surface_,command,true))return;
        const auto *image=battle_image(command);
        if(!image)return;
        const bp::Event event{bp::EventKind::primary_down,double(command.x),double(command.y),image->frame,environment_.revision()};
        battle_pending_=battle_.ring_wheel_input(event,*image,b,ram,{0x2b9da8,c.r[16].w[0],sp},
            battle_environment(),command.action==desktop_input::PointerAction::increment?-1:1);
    } else if (seam==Seam::before_selector || seam==Seam::before_target_selector) {
        if(seam==Seam::before_selector&&b.stage==bp::Stage::command&&battle_pending_&&battle_.wheel_pending())return;

        battle_.cancel(); battle_pending_=false;
        if (!battle_presented_valid_ || consumed_battle_==b.generation) return;
        desktop_input::PointerCommand command{};
        for (unsigned n=0;n!=16 && transport_.take(frame_,menu_surface_,command);++n) {
            battle_.cancel();
            if ((!selects_row(command.action) && command.action!=desktop_input::PointerAction::cancel && command.action!=desktop_input::PointerAction::increment && command.action!=desktop_input::PointerAction::decrement) || command.x<0 || command.x>=65536 ||
                command.y<0 || command.y>=65536) continue;
            const auto *found=battle_image(command);
            if (!found) continue; // unknown/retired image: NEVER latest fallback
            const auto &image=*found;
            const bool target=b.stage==bp::Stage::target;
            if (target != (seam==Seam::before_target_selector)) continue;
            const bp::Update update{target ? 0x1e2704u : 0x2b9df4u,target ? c.r[4].w[0] : c.r[16].w[0],sp};
            const auto environment=battle_environment();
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
            // A focus setter rotates the entire command carousel. Repeating it on
            // motion would put another command under a nearly stationary cursor.
            // Highlight the admitted icon in place until the next input instead.
            if (!target && action.kind==bp::ActionKind::focus) {
                hovered_command_=action.command_id;
                battle_hover_epoch_=command.gesture;
                return;
            }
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

std::uint32_t Coordinator::battle_ring_read(Cpu&c,SourceRam ram,std::uint32_t original,std::uint32_t pc){
    frame_boundary(ram);
    if(owner_!=Owner::battle||battle_identity_.stage!=at1_battle_pointer::Stage::command||!battle_pending_)return original;
    const bool held=pc==0x2b9dc0||pc==0x2b9ddc;
    const auto operand=battle_.ring_navigation_read(ram,battle_identity_,
        {pc,held?c.r[16].w[0]:c.r[4].w[0],c.r[29].w[0],held?ram.u32(c.r[29].w[0]+16):c.r[31].w[0]},
        battle_environment(),original);
    if(battle_.wheel_pending())return operand;
    // A competing native read can also terminate this wheel sequence.
    // In either case discard clicks queued against the old ring.
    retire_battle_input(true);
    if(operand!=original)at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
    return operand;
}
std::uint32_t Coordinator::battle_selector_operand(Cpu &c, SourceRam ram, std::uint32_t original,
                                                   bool cancelling,std::uint32_t navigation_pc) {
    if (!battle_pending_) return original;
    if(original || native_pad_activity(ram)){retire_battle_input(true);return original;}
    if(bool(navigation_pc)!=battle_.wheel_pending() || cancelling!=battle_.cancel_pending())return original;
    const auto operand=battle_.pressed_read(ram,battle_identity_,
        {navigation_pc?navigation_pc:(battle_identity_.stage==at1_battle_pointer::Stage::target ? (cancelling?0x1e2730u:0x1e2710u) : 0x11e870u),
         c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]},
        battle_environment(),original);
    if(navigation_pc && battle_.wheel_pending())return operand;
    if(operand!=original)at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
    if(navigation_pc) {
        retire_battle_input(true);
    } else {
        if(operand!=original)consumed_battle_=battle_identity_.generation;
        revoke();
    }
    return operand;
}
std::uint32_t Coordinator::battle_navigation_pressed(Cpu &c,SourceRam ram,std::uint32_t original,bool down) {
    frame_boundary(ram);
    if(owner_!=Owner::battle)return original;
    return battle_selector_operand(c,ram,original,false,down?0x1e27d4u:0x1e2754u);
}
} // namespace ps2::at1_desktop_pointer
