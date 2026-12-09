// Resolve field clicks against the presented camera and original movement owner.
#include "coordinator.hpp"
#include "desktop_pointer.hpp"
#include "ps2/cpu.hpp"
#include "ps2/system.hpp"
#include "at1_guest_source_ram.hpp"
#include "at1_field_camera.hpp"
#include "input_response_qpc.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <limits>
#include <bit>

namespace ps2::at1_desktop_pointer {
bool Coordinator::field_unblocked(SourceRam ram) const {
    const auto battle=ram.u32(0x863dd0);
    if(!field_enabled_||!environment_.available()||menu_depth_||framework_depth_||
       save_entry_stack_||equipment_entry_stack_||equipment_object_||title_session_.object()||
       extra_session_.object()||items_.binding().active||recipe_.binding().active||
       at1_system_menu::pointer_live()||(battle&&ram.range(battle,0x1b2ba0)))
        return false;
    const auto c=choice_.binding();
    if(c.generation&&c.group>=0&&ram.range(c.descriptor,1111)&&ram[c.descriptor+1110])return false;
    constexpr auto b=at1_dialogue_pointer::base;
    if (!ram.range(b,2420)) return false;
    if (!ram[b+2410]) return true;
    // The dialogue input mode survives both the last balloon and a pool
    // reset. Only an assigned current index or a live slot still owns it.
    if (ram.u16(b+2400)!=0xffff) return false;
    for (unsigned i=0;i<5;++i)
        if (ram.u16(b+i*at1_dialogue_pointer::stride)!=0xffff) return false;
    return true;
}
void Coordinator::field_observe(Cpu &c,std::uint32_t pc) {
    if(!field_enabled_)return;
    const auto ram=guest_source_ram();
    using namespace at1_field_pointer;
    const Site *site=nullptr;
    for(const auto &s:sites)if(s.pc==pc){site=&s;break;}
    if(!site||!ram.range(pc,4)||ram.u32(pc)!=site->word){field_enabled_=false;if(owner_==Owner::field)handoff(Owner::none);return;}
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
        const auto *world=field_camera::world_matrix(c.r[14].w[0]);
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
    [[maybe_unused]] const bool drove=field_.drive(c,ram,collection_token_,[](unsigned at,std::uint8_t value){st8(at,value);});
#ifdef _WIN32
    if (observed_goal && drove) input_attempt={collection_token_,position(ram,actor+96)};
#endif
}

} // namespace ps2::at1_desktop_pointer
