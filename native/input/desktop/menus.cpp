// Admit main, title, save and framework menus from their original call sites.
#include "coordinator.hpp"
#include "desktop_pointer.hpp"
#include "ps2/cpu.hpp"
#include "ps2/system.hpp"
#include "at1_guest_source_ram.hpp"
#include "at1_source_menu_registry.hpp"
#include "at1_title_source.hpp"
#include "at1_widescreen.hpp"
#include <algorithm>
#include <limits>

namespace ps2::at1_desktop_pointer {
using ::at1::source_ui::native_menu_spec;

namespace {
constexpr std::uint32_t menu_words[][2] = {
    {0x2bf4ec,0x340caf30}, {0x2bf064,0x27bdffe0}, {0x2bf544,0x5600000a},
    {0x2bf5b0,0x240f0001}, {0x2bf5dc,0x0040802d}, {0x2bf6ac,0x0c042162},
    {0x2bf6cc,0x019d6821},
};
}

at1_crafting_pointer::Binding Coordinator::main_menu_binding() const noexcept {
    return menu_depth_ ? menus_[menu_depth_-1].binding : at1_crafting_pointer::Binding{};
}

namespace {
// Field Tab calls 2BF4EC with mode zero. Its Items row recursively enters
// a second 44848-byte frame, dispatches through 2BF2E8 (32 bytes), then
// 2C5408 (29472) runs one 13CC38 framework (48). The saved stack is the
// 16-byte picture finish, not the top of the menu or an arbitrary widget.
constexpr unsigned menu_bytes=44848;
bool menu_picture(Coordinator::SourceRam ram,unsigned caller,unsigned stack,Coordinator::MenuCheckpoint m) {
    if(!stack || (stack&15) || !ram.range(m.root,menu_bytes) ||
       !ram.eq32(m.root+menu_bytes-8,0x2bf744) ||
       !ram.eq32(m.root,at1_crafting_pointer::menu_template) || !ram.eq16(m.root+1080,4))
        return false;
    for(const auto &[pc,word]:menu_words)
        if(!ram.eq32(pc,word))return false;
    // The field builder emits seven rows, plus optional row 5. The
    // selector and row descriptor table must still belong to this root.
    const auto count=ram.u32(m.root+12);
    if((count!=7 && count!=8) || !ram.eq32(m.root+24,m.root+1120) ||
       !ram.eq32(m.root+1116,count) || ram.u16(m.root+1052)!=count ||
       ram.u16(m.root+1058)>=count)return false;
    if(!m.items)return caller==0x2bf69c && std::uint64_t(stack)+16==m.root;
    return caller==0x13cd58 && std::uint64_t(stack)+16+48==m.items &&
        std::uint64_t(m.items)+29472+32+menu_bytes==m.root &&
        ram.eq32(m.items-16,0x2c54b0) && ram.eq32(m.items+29464,0x2bf38c) &&
        ram.eq32(m.items+29472+16,0x2bf568) && ram.eq32(m.root-8,0x2bf5dc) &&
        ram.eq16(m.root+1058,0);
}
}

bool Coordinator::capture_menu_checkpoint(SourceRam ram,unsigned caller,unsigned stack,MenuCheckpoint &out) const {
    const bool items=owner_==Owner::items;
    if(!enabled_ || (!items && owner_!=Owner::main_menu) || menu_depth_!=(items?2u:1u) ||
       framework_depth_!=(items?1u:0u) || save_entry_stack_ || equipment_object_ ||
       at1_system_menu::pointer_live())return false;
    const auto &root=menus_[0];
    const auto &b=root.binding;
    if(!b.generation || b.menu!=root.stack || b.mode!=0 || b.active==items ||
       b.consumer!=at1_crafting_pointer::Consumer::main_menu)return false;
    const auto list=items_.binding();
    if(items) {
        const auto &f=framework_[0];
        if(!list.active || !list.generation || !f.scope || f.object!=list.owner || f.stack!=list.owner ||
           f.caller!=0x2c54b0 || f.initial_stage || menus_[1].stack+menu_bytes!=root.stack ||
           menus_[1].binding.generation || !at1_items_pointer::checkpoint_list(ram,list))return false;
    } else if(list.active)return false;
    const MenuCheckpoint saved{root.stack,list.owner};
    if(!menu_picture(ram,caller,stack,saved))return false;
    out=saved;
    return true;
}

bool Coordinator::restore_menu_checkpoint(SourceRam ram,unsigned caller,unsigned stack,MenuCheckpoint saved) {
    // reset_timeline retired every old owner. A failed validation is a
    // failed machine load: the caller restores the pre-load snapshot.
    if(!enabled_ || menu_depth_ || framework_depth_ || owner_!=Owner::none ||
       !menu_picture(ram,caller,stack,saved) || !serial(menu_serial_))return false;
    if(saved.items) {
        if(!serial(framework_serial_) || !items_.restore_checkpoint(ram,saved.items))return false;
        framework_[0]={saved.items,saved.items,framework_serial_,0x2c54b0,0};
        framework_depth_=1;
        menus_[1]={saved.root-menu_bytes,{}};
    }
    menus_[0]={saved.root,{saved.root,menu_serial_,0,at1_crafting_pointer::Consumer::main_menu,!saved.items}};
    menu_depth_=saved.items?2:1;
    // The following frame must still be drawn and acknowledged before
    // the new lifetime can consume input. No synthetic click or key edge.
    return true;
}

Coordinator::KeyboardMenuBinding Coordinator::keyboard_menu_binding(SourceRam ram) const {
    const auto o=equipment_object_;
    const bool indexed=keyboard_menu_owner_==Owner::cards;
    const bool formation=keyboard_menu_owner_==Owner::formation;
    const bool shop=keyboard_menu_owner_==Owner::shop;
    const auto *spec=native_menu_spec(keyboard_menu_owner_);
    if (!spec || !equipment_ready_ || !o || !framework_depth_ || !ram.range(o,spec->object_bytes)) return {};
    const auto &top=framework_[framework_depth_-1];
    const auto count=spec->stages.size();
    if (top.object!=o || !top.scope || ram.u32(o+8)!=o ||
        ram.u32(o+28)!=count || ram.u16(o)>=count ||
        !ram.u32(o+1032) || ram.u32(o+1032)>16) return {};
    for(unsigned i=0;i<spec->callbacks.size();++i)
        if(ram.u32(o+12+i*4)!=spec->callbacks[i]) return {};
    if(indexed) {
        const bool extra=cards_extra_scope_!=0;const unsigned base=extra?2:0;
        if(framework_depth_<=base)return {};
        const auto &root=framework_[base];
        if(extra) {
            const auto parent=extra_binding(ram,ExtraChild::cards);
            if(!parent.object||parent.scope!=cards_extra_scope_||std::uint64_t(equipment_entry_stack_)+80!=parent.object||
               ram.u32(equipment_entry_stack_)!=0x2d42fc||ram.u32(equipment_entry_stack_+24)!=0x13cd18)return {};
        }
        if(ram.u32(o+32672)!=(extra?1u:0u)||(extra&&ram.u32(o+32688)!=0x2c6d80)||root.object!=o||root.stack!=o||root.caller!=0x2c6d40||root.initial_stage!=0)return {};
        if(framework_depth_==base+1) {if(ram.u16(o)!=0)return {};}
        else if(framework_depth_==base+2) {
            if(std::uint64_t(top.stack)+80!=o||top.caller!=0x2c66b0||top.initial_stage<1||top.initial_stage>4||
               ram.u16(o)!=top.initial_stage||ram.u32(top.stack+16)!=0x13cd18||ram.u32(top.stack-16)!=0x2c66b0)return {};
        } else return {};
    }
    if(keyboard_menu_owner_==Owner::install) {
        const auto &root=framework_[0];
        if(framework_depth_>5 || root.object!=o || root.stack!=o || root.caller!=0x312478 || root.initial_stage!=0 ||
           ram.u16(o)!=framework_depth_-1 || (ram.u32(o+171224)&512)) return {};
        constexpr std::uint32_t callers[]={0x311170,0x3114ec,0x3118a8,0x311e58};
        constexpr unsigned callback_bytes[]={32,48,48,64}, saved_return[]={16,32,32,48};
        for(unsigned i=1;i<framework_depth_;++i) {
            const auto &parent=framework_[i-1], &child=framework_[i];
            if(child.object!=o || child.initial_stage!=i || child.caller!=callers[i-1] ||
               std::uint64_t(child.stack)+48+callback_bytes[i-1]!=parent.stack ||
               ram.u32(child.stack+saved_return[i-1])!=0x13cd18 || ram.u32(child.stack-16)!=child.caller) return {};
        }
    }
    if(keyboard_menu_owner_==Owner::help) {
        const auto &root=framework_[0];
        if(root.object!=o || std::uint64_t(root.stack)+16!=equipment_entry_stack_ || root.caller!=0x2cd308 || root.initial_stage!=0 ||
           ram.u32(equipment_entry_stack_-8)!=0x2bf404) return {};
        if(framework_depth_==1) { if(ram.u16(o)!=0)return {}; }
        else if(framework_depth_==2) {
            if(std::uint64_t(top.stack)+64!=root.stack || top.caller!=0x2ccf34 || top.initial_stage!=1 || ram.u16(o)!=1 ||
               ram.u32(top.stack+8)!=0x13cd18 || ram.u32(top.stack-16)!=0x2ccf34) return {};
        } else return {};
    }
    if(keyboard_menu_owner_==Owner::song_magic) {
        if(framework_depth_!=1 || top.stack+16!=o || top.caller!=0x2cad90 || top.initial_stage!=0 ||
           ram.u32(o+15488)!=0xffffffffu || ram.u32(o-8)!=0x2cadc0) return {};
    }
    if(formation) {
        const auto &root=framework_[0];
        if(root.object!=o || root.stack!=o || root.caller!=0x2c8b6c || root.initial_stage!=0) return {};
        if(framework_depth_==1) { if(ram.u16(o)!=0)return {}; }
        else if(framework_depth_==2) {
            constexpr std::uint32_t callers[]={0x2c85e0,0x2c8610,0x2c8638};
            if(top.initial_stage<1 || top.initial_stage>3 || std::uint64_t(top.stack)+96!=o ||
               top.caller!=callers[top.initial_stage-1] || ram.u16(o)!=top.initial_stage ||
               ram.u32(top.stack+40)!=0x13cd18 || ram.u32(top.stack-16)!=top.caller) return {};
        } else return {};
    }
    const auto widget=at1_shop_pointer::widget(ram.u16(o));
    if (shop && (widget==at1_shop_pointer::Widget::none || ram.u16(o+1038)!=shop_id_)) return {};
    if (shop && widget==at1_shop_pointer::Widget::quantity) {
        constexpr unsigned quantity=73360, numeric=quantity+48;
        if(!(ram.u32(o+quantity+84)&0x10000) || !(ram.u32(o+numeric)&1) ||
           static_cast<std::int32_t>(ram.u32(o+numeric+16))<=0 ||
           static_cast<std::int32_t>(ram.u32(o+numeric+4))<static_cast<std::int32_t>(ram.u32(o+numeric+8)) ||
           static_cast<std::int32_t>(ram.u32(o+numeric+4))>static_cast<std::int32_t>(ram.u32(o+numeric+12)))return {};
    }
    for(unsigned i=0;i<count;++i)
        if(ram.u32(o+32+i*4)!=spec->stages[i].initialize ||
           ram.u32(o+432+i*4)!=spec->stages[i].update) return {};
    return {o,equipment_generation_,top.scope,((shop||indexed||formation||keyboard_menu_owner_==Owner::help||keyboard_menu_owner_==Owner::install)?ram.u16(o):0u)|(indexed&&cards_extra_scope_?(0x10000u|(ram.u32(title_session_.object()+2408)<<20)):0u)};
}
std::uint64_t Coordinator::title_load_scope(SourceRam ram, std::uint32_t entry_stack) const {
    return ::at1::source_ui::observe_title_load_scope(ram,{menu_depth_,framework_depth_,framework_[0]},entry_stack);
}
::at1::source_ui::TitleSourceContext Coordinator::title_context() const {
    return {title_session_.object(),title_session_.entry(),title_session_.ready(),title_session_.child_pending(),
            menu_depth_,framework_depth_,framework_[0]};
}
Coordinator::KeyboardMenuBinding Coordinator::title_binding(SourceRam ram) const {
    const auto observed=::at1::source_ui::observe_title_source(ram,title_context());
    return observed?KeyboardMenuBinding{observed->object,title_generation_,observed->scope,observed->phase}:KeyboardMenuBinding{};
}
void Coordinator::title_observe(Cpu &c,std::uint32_t pc,SourceRam ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d3db0) {
        title_session_.reset();
        if(!menu_depth_&&!framework_depth_&&c.r[31].w[0]==0x14377c&&sp>=2464&&!(sp&15)&&ram.range(sp-2464,2464)) {
            if(!serial(title_generation_))return;
            title_session_.begin(sp-2464,sp);
        }
        revoke();
    } else if(pc==0x2d3e54) {
        title_session_.mark_ready(title_session_.object()&&sp==title_session_.object()&&ram.u32(sp+2448)==0x14377c&&ram.u32(sp+8)==sp);
        revoke();
    } else if(pc==0x2d3e60) {
        if(sp==title_session_.object()){title_session_.end();revoke();}
    } else if(pc==0x2d3c18 || pc==0x2d3d9c) {
        if(title_session_.object()&&c.r[16].w[0]==title_session_.object()&&std::uint64_t(sp)+80==title_session_.object()&&ram.u32(sp+16)==0x13cd18) {
            if(pc==0x2d3c18&&c.r[17].w[0]==1){title_session_.suspend_child();revoke();}
            else if(pc==0x2d3d9c&&title_session_.child_pending()){title_session_.resume_child();revoke();}
        }
    }
    if(pc!=0x2d358c)frame_boundary(ram);
    if(pc==0x2d3504) {
        const auto binding=title_binding(ram);
        const bool valid=begin_menu_draw(c,Owner::title,binding,binding.object);
        at1_widescreen::session().begin_title_rows(valid?binding.object:0,valid && binding.phase==1);
    } else if(pc==0x2d358c) {
        const auto binding=title_binding(ram);
        if(finish_menu_draw(c,ram,Owner::title,binding,binding.object))
            title_collected_={binding,at1_widescreen::session().finish_title_rows(binding.object),
                              binding.phase==1 ? 1u : ram.u32(binding.object+2408)};
    }
}

Coordinator::KeyboardMenuBinding Coordinator::save_binding(SourceRam ram) const {
    const auto o=save_object_;
    // Slot navigation, or the one source-identified Save overwrite prompt.
    // Other messages, formatting, I/O progress and alternate entry modes stay closed.
    if(!save_ready_ || !save_entry_stack_ || !save_loop_stack_ ||
       (save_title_scope_ ? title_load_scope(ram,save_entry_stack_)!=save_title_scope_ : framework_depth_!=0) ||
       !ram.range(o,63104) || ram.u32(save_global_)!=o ||
       (save_mode_!=2 && save_mode_!=3) || ram.u16(o+63078)!=save_mode_ || ram.u16(o+63090)>=12 ||
       (ram.u32(o+63096)&2) || ram.u32(save_entry_stack_-(save_mode_==2?16:8))!=save_caller_ ||
       ram.u32(save_loop_stack_+24)!=(save_mode_==2?0x30c438u:0x30c548u)) return {};
    const auto phase=ram.u16(o+63076);
    if(phase!=2) {
        const auto w=o+308;
        if(save_mode_!=3 || phase!=10 || ram.u16(o+63080)!=17 ||
           ram.u32(w)!=0x417c30 || ram.u32(w+12)!=2 || ram.u32(w+16)!=1 || ram.u32(w+24)!=o+1388 ||
           ram.u16(w+1052)!=2 || ram.u16(w+1054)!=1 || ram.u16(w+1058)>=2 ||
           !(ram.u16(w+1064)&256) || !ram[w+1070] ||
           ram.u16(o+1388)!=3 || ram.u16(o+1390)!=3 || ram.u32(o+1392)!=0xa80000-26056 ||
           ram.u16(o+1396)!=3 || ram.u16(o+1398)!=3 || ram.u32(o+1400)!=0xa80000-26048) return {};
    }
    // A slot ACK cannot authenticate the overwrite popup, or vice versa.
    return {o,save_generation_,save_loop_stack_,save_mode_|(phase<<8)|(save_title_scope_?0x10000u:0u)};
}
void Coordinator::save_observe(Cpu &c, std::uint32_t pc, SourceRam ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x30c4e8 || pc==0x30c3e0) {
        const bool load=pc==0x30c3e0;
        save_mode_=load?2:3;save_caller_=0;save_title_scope_=0;
        save_ready_=false;save_object_=save_entry_stack_=save_global_=save_loop_stack_=0;
        const bool ingame=menu_depth_ && c.r[31].w[0]==(load?0x2bf34cu:0x2bf33cu) &&
            std::uint64_t(sp)+32==menus_[menu_depth_-1].stack;
        const auto title=load && c.r[31].w[0]==0x2d3ca4 ? title_load_scope(ram,sp) : 0;
        if((ingame || title) && sp>=(load?64u:48u) && !(sp&15) && c.r[28].w[0]>=20544 &&
           ram.range(c.r[28].w[0]-20544,4)) {
            if(!serial(save_generation_))return;
            save_entry_stack_=sp;save_global_=c.r[28].w[0]-20544;
            save_caller_=c.r[31].w[0];save_title_scope_=title;
        }
        revoke();
    } else if(pc==0x30c0f0) {
        const auto object=ram.u32(save_global_);
        if(save_entry_stack_ && std::uint64_t(sp)+(save_mode_==2?64:48)==save_entry_stack_ &&
           c.r[28].w[0]>=20544 && c.r[28].w[0]-20544==save_global_ &&
           ram.u32(save_entry_stack_-(save_mode_==2?16:8))==save_caller_ &&
           ram.u32(sp+24)==(save_mode_==2?0x30c438u:0x30c548u) &&
           object && !(object&15) && ram.range(object,63104)) {
            save_object_=object;save_loop_stack_=sp;save_ready_=true;
        } else {save_ready_=false;save_object_=save_loop_stack_=0;}
    } else if(pc==0x30c34c && sp==save_loop_stack_) {
        save_ready_=false;revoke();
    } else if(((pc==0x30c578 && save_mode_==3) || (pc==0x30c4d4 && save_mode_==2)) &&
              std::uint64_t(sp)+(save_mode_==2?32:16)==save_entry_stack_) {
        save_ready_=false;save_object_=save_global_=save_entry_stack_=save_loop_stack_=save_caller_=0;save_title_scope_=0;revoke();
    }
    if(pc!=0x30c334)frame_boundary(ram);
    if((pc==0x30c314 || pc==0x30c334) && owner_==Owner::save_slots) {
        const auto b=save_binding(ram);
        const bool valid=b.object && sp==save_loop_stack_ && c.r[28].w[0]-20544==save_global_ && c.r[18].w[0]==0xade9c0;
        if(pc==0x30c334 && valid && draw_.candidate==Navigation{b})drawn_navigation_=b;
        draw_={};
        if(pc==0x30c314 && valid)draw_.candidate=b;
    }
}
void Coordinator::menu_keyboard_observe(Cpu &c, std::uint32_t pc, SourceRam ram) {
    if(!enabled_)return;
    using Observer=void (Coordinator::*)(Cpu &,std::uint32_t,SourceRam);
    struct Site { std::uint32_t pc, word; Observer observer; };
    // One source entry owns both instruction admission and the native observer.
    // Sorted PCs keep lookup bounded without dynamic registration or allocation.
    static constexpr Site sites[] = {
#define AT1_MENU_SITE(unit,pc,word,observer) {pc,word,&Coordinator::observer},
#include "at1_menu_keyboard_sites.inc"
#undef AT1_MENU_SITE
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
    if(site==std::end(sites) || site->pc!=pc || !site->observer || ram.u32(pc)!=site->word){cancel();return;}
    (this->*site->observer)(c,pc,ram);
}
bool Coordinator::begin_menu_draw(const Cpu &c,Owner owner,Navigation binding,std::uint32_t object,unsigned offset) {
    if(owner_!=owner)return false;
    draw_={};
    const auto sp=c.r[29].w[0];
    if(!object || c.r[5].w[0]!=object || c.r[31].w[0]!=0x13cd50 || std::uint64_t(sp)+offset!=object)return false;
    draw_={binding,sp,c.r[4].w[0],collection_token_};
    return true;
}
bool Coordinator::finish_menu_draw(const Cpu &c,SourceRam ram,Owner owner,const Navigation &binding,std::uint32_t reference) {
    if(owner_!=owner)return false;
    const auto sp=c.r[29].w[0];
    const bool valid=draw_.candidate==binding && c.r[16].w[0]==reference &&
        std::uint64_t(sp)+32==draw_.stack && ram.u32(sp+16)==0x13cd50 &&
        (owner!=Owner::grathnode || draw_.token==collection_token_);
    if(valid)drawn_navigation_=binding;
    draw_={};
    return valid;
}
void Coordinator::framework_menu_observe(Cpu &c,std::uint32_t pc,SourceRam ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2c6c6c) {
        equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;keyboard_menu_owner_=Owner::cards;cards_extra_scope_=0;
        const auto parent=extra_binding(ram,ExtraChild::cards);
        const bool extra=parent.object&&framework_depth_==2&&c.r[4].w[0]==1&&c.r[31].w[0]==0x2c6d80&&
            std::uint64_t(sp)+80==parent.object&&ram.u32(sp)==0x2d42fc&&ram.u32(sp+24)==0x13cd18;
        const bool ingame=menu_depth_&&!framework_depth_&&c.r[4].w[0]==0&&c.r[31].w[0]==0x2c6d64&&
            std::uint64_t(sp)+48==menus_[menu_depth_-1].stack&&ram.u32(sp)==0x2bf3d4;
        if((extra||ingame)&&sp>=32704&&!(sp&15)&&ram.range(sp-32704,32704)) {
            if(!serial(equipment_generation_))return;
            equipment_entry_stack_=sp;equipment_object_=sp-32704;cards_extra_scope_=extra?parent.scope:0;
        }
        revoke();
    } else if(pc==0x2c6cbc) {
        const bool extra=cards_extra_scope_!=0;
        equipment_ready_=keyboard_menu_owner_==Owner::cards&&equipment_object_&&sp==equipment_object_&&
            ram.u32(sp+8)==sp&&ram.u32(sp+24)==0x2c6500&&ram.u32(sp+32672)==(extra?1u:0u)&&
            ram.u32(equipment_entry_stack_-16)==(extra?0x2c6d80u:0x2c6d64u)&&ram.u32(equipment_entry_stack_)==(extra?0x2d42fcu:0x2bf3d4u);
    } else if(pc==0x2dd488) {
        equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;keyboard_menu_owner_=Owner::shop;
        const auto parent=c.r[16].w[0], stage=ram.u16(parent);
        if(framework_depth_ && c.r[31].w[0]==0x2e4bfc && sp>=73584 && !(sp&15) &&
           framework_[framework_depth_-1].object==parent && std::uint64_t(sp)+64==framework_[framework_depth_-1].stack &&
           ram.range(parent,2290) && stage<100 && ram.u32(parent+432+stage*4)==0x2e4bd4 &&
           ram.u32(sp+8)==0x13cd18 && ram.u32(0x2e4bd4)==0x27bdfff0 && ram.u32(0x2e4bf4)==0x0c0b7522 &&
           std::uint16_t(c.r[4].w[0])==ram.u16(parent+2288) && ram.range(sp-73584,73584)) {
            if(!serial(equipment_generation_))return;
            equipment_entry_stack_=sp;equipment_object_=sp-73584;shop_id_=std::uint16_t(c.r[4].w[0]);
        }
        revoke();
    } else if(pc==0x2dd4f8) {
        equipment_ready_=keyboard_menu_owner_==Owner::shop && equipment_object_ && sp==equipment_object_ &&
            ram.u32(sp+8)==sp && ram.u32(sp+24)==0x2dbba8 && ram.u32(equipment_entry_stack_-8)==0x2e4bfc;
    } else if(pc==0x312400) {
        keyboard_menu_owner_=Owner::install;equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;
        if(menu_depth_ && sp>=171248 && !(sp&15) && c.r[31].w[0]==0x2bf468 &&
           std::uint64_t(sp)+32==menus_[menu_depth_-1].stack && ram.range(sp-171248,171248)) {
            if(!serial(equipment_generation_))return;
            equipment_entry_stack_=sp;equipment_object_=sp-171248;
        }
    } else if(pc==0x31246c) {
        const auto o=equipment_object_;
        equipment_ready_=keyboard_menu_owner_==Owner::install && o && sp==o && ram.u32(o+8)==o &&
            ram.u32(o+24)==0x310a8c && ram.u32(equipment_entry_stack_-16)==0x2bf468 && !(ram.u32(o+171224)&512);
    } else if(pc==0x2cd268) {
        keyboard_menu_owner_=Owner::help;equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;
        if(menu_depth_ && sp>=16 && !(sp&15) && c.r[31].w[0]==0x2bf404 &&
           std::uint64_t(sp)+32==menus_[menu_depth_-1].stack) equipment_entry_stack_=sp;
        revoke();
    } else if(pc==0x2cd280) {
        const auto o=c.r[2].w[0];
        if(keyboard_menu_owner_==Owner::help && equipment_entry_stack_ && std::uint64_t(sp)+16==equipment_entry_stack_ &&
           c.r[31].w[0]==0x2cd280 && ram.u32(sp+8)==0x2bf404 && o && !(o&15) && ram.range(o,9840)) {
            if(!serial(equipment_generation_))return;
            equipment_object_=o;
        } else {equipment_object_=equipment_entry_stack_=0;equipment_ready_=false;}
    } else if(pc==0x2cd2fc) {
        const auto o=equipment_object_;
        equipment_ready_=keyboard_menu_owner_==Owner::help && o && std::uint64_t(sp)+16==equipment_entry_stack_ &&
            c.r[16].w[0]==o && ram.u32(sp+8)==0x2bf404 && ram.u32(o+8)==o && ram.u32(o+24)==0x2ccc08;
    } else if(pc==0x2cd308) {
        if(keyboard_menu_owner_==Owner::help && std::uint64_t(sp)+16==equipment_entry_stack_ && c.r[16].w[0]==equipment_object_) {
            equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;revoke();
        }
    } else if(pc==0x2cada8) {
        keyboard_menu_owner_=Owner::song_magic;equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;
        if(menu_depth_ && sp>=15520 && !(sp&15) && c.r[31].w[0]==0x2bf3b4 &&
           std::uint64_t(sp)+32==menus_[menu_depth_-1].stack && ram.range(sp-15520,15520)) {
            if(!serial(equipment_generation_))return;
            equipment_entry_stack_=sp;equipment_object_=sp-15520;
        }
    } else if(pc==0x2cad84) {
        const auto o=equipment_object_;
        equipment_ready_=keyboard_menu_owner_==Owner::song_magic && o && std::uint64_t(sp)+16==o &&
            c.r[16].w[0]==o && ram.u32(o+8)==o && ram.u32(o+24)==0x2ca7ec &&
            ram.u32(equipment_entry_stack_-16)==0x2bf3b4 && ram.u32(o-8)==0x2cadc0 && ram.u32(o+15488)==0xffffffffu;
    } else if(pc==0x310588 || pc==0x2c3d34 || pc==0x2c8aa0) {
        const bool status=pc==0x2c3d34, formation=pc==0x2c8aa0;
        keyboard_menu_owner_=formation?Owner::formation:status?Owner::status:Owner::equipment;
        const unsigned size=native_menu_spec(keyboard_menu_owner_)->object_bytes;
        const unsigned caller=formation?0x2bf3e4:status?0x2bf3c4:0x2bf3a4;
        equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;
        // Only actual Equipment ID6, Formation ID7 or Status ID8 dispatch from the native main menu.
        // A source draw, reused address or other call site cannot create it.
        if(menu_depth_ && sp>=size && !(sp&15) && c.r[31].w[0]==caller &&
           std::uint64_t(sp)+32==menus_[menu_depth_-1].stack && ram.range(sp-size,size)) {
            if(!serial(equipment_generation_))return;
            equipment_entry_stack_=sp;equipment_object_=sp-size;
        }
    } else if(pc==0x3105ec || pc==0x2c3d98 || pc==0x2c8b00) {
        const bool status=pc==0x2c3d98, formation=pc==0x2c8b00;
        if(keyboard_menu_owner_==(formation?Owner::formation:status?Owner::status:Owner::equipment) && equipment_object_ && sp==equipment_object_ &&
           ram.u32(sp+8)==sp && ram.u32(sp+24)==(formation?0x2c82d8u:status?0x2c2784u:0x30dafcu) &&
           ram.u32(equipment_entry_stack_-16)==(formation?0x2bf3e4u:status?0x2bf3c4u:0x2bf3a4u)) equipment_ready_=true;
        else {equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;}
    } else if(pc==0x310604 || pc==0x2c3e24 || pc==0x2dd6c0 || pc==0x2c6d48 || pc==0x2c8b74 || pc==0x2cadc0 || pc==0x312480) {
        if(sp==equipment_object_){equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;}
    } else if(pc==0x13cc38) {
        // Observe ALL native framework frames. Unknown nested modals block the
        // equipment owner rather than inheriting its keyboard authorization.
        const auto object=c.r[4].w[0];
        if(framework_depth_==framework_.size() || (sp&15) || sp<48 ||
           !ram.range(sp-48,48) || !ram.range(object,1036) ||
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
    if(!draw || owner_!=draw->owner)return;
    const auto binding=keyboard_menu_binding(ram);
    if(pc==draw->callbacks[3]) {
        draw_={};
        if(keyboard_menu_owner_==draw->owner && binding.object && c.r[5].w[0]==binding.object &&
           c.r[31].w[0]==0x13cd50 && std::uint64_t(sp)+48==framework_[framework_depth_-1].stack) {
            draw_={binding,sp};
        }
    } else {
        const auto &completion=draw->draw;
        const auto reference=completion.fixed_reference ? completion.fixed_reference : binding.object;
        if(keyboard_menu_owner_==draw->owner && binding.object && draw_.candidate==Navigation{binding} &&
           c.r[completion.reference_register].w[0]==reference && std::uint64_t(sp)+completion.stack_bytes==draw_.stack &&
           ram.u32(sp+completion.saved_return)==0x13cd50) {
            drawn_navigation_=binding;
        }
        draw_={};
    }
}

void Coordinator::menu_lifetime(Cpu &c, std::uint32_t pc, SourceRam ram) {
    const auto site=std::find_if(std::begin(menu_words),std::end(menu_words),[pc](const auto &w){return w[0]==pc;});
    if (site==std::end(menu_words)) return;
    if (ram.u32(pc)!=(*site)[1]) { cancel(); return; }
    const auto sp=c.r[29].w[0];
    if (pc==0x2bf4ec) {
        if (menu_depth_==menus_.size() || sp<menu_bytes || !ram.range(sp-menu_bytes,menu_bytes)) { cancel(); return; }
        if (menu_depth_) menus_[menu_depth_-1].binding.active=false;
        handoff(Owner::none);
        menus_[menu_depth_++]={sp-menu_bytes,{}};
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
} // namespace ps2::at1_desktop_pointer
