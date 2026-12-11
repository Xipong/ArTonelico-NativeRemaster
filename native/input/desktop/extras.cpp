// Capture the title Extras children: music, movies, gallery and character pages.
#include "coordinator.hpp"
#include "desktop_pointer.hpp"
#include "ps2/cpu.hpp"
#include "ps2/system.hpp"
#include "at1_source_ui.hpp"
#include "at1_title_source.hpp"
#include "at1_widescreen.hpp"
#include <algorithm>
#include <limits>

namespace ps2::at1_desktop_pointer {
std::uint64_t Coordinator::extra_parent_scope(SourceRam ram,std::uint32_t entry) const {
    return ::at1::source_ui::observe_title_extra_scope(ram,title_context(),entry);
}
Coordinator::KeyboardMenuBinding Coordinator::extra_binding(SourceRam ram,ExtraChild child) const {
    const ::at1::source_ui::ExtraSourceContext context{
        extra_session_.object(),extra_session_.entry(),extra_session_.ready(),extra_session_.child_pending(),
        extra_parent_scope_,title_context(),framework_[1]};
    const auto observed=::at1::source_ui::observe_extra_source(ram,context,child);
    return observed?KeyboardMenuBinding{observed->object,extra_generation_,observed->scope,observed->phase}:KeyboardMenuBinding{};
}
void Coordinator::reset_extra() {
    extra_session_.reset();extra_parent_scope_=cards_extra_scope_=reyvateil_detail_scope_=0;
    music_.frame=movie_.frame=gallery_frame_=grathnode_frame_=reyvateil_frame_={};
    music_.child_pending=movie_.child_pending=false;
}

// Entry and return discard child-specific transient state even when entry validation fails.
// Generation counters survive resets so input from prior visits cannot be replayed.
bool Coordinator::update_extra_child(Cpu &c,std::uint32_t pc,SourceRam ram,const ExtraChildSites &sites,
        ExtraChildFrame &frame,std::uint64_t &generation) {
    const auto sp=c.r[29].w[0];
    if (pc==sites.enter) {
        frame={};
        const auto parent=extra_binding(ram,sites.child);
        if (parent.object && framework_depth_==2 && std::uint64_t(sp)+64==parent.object && ram.u32(sp+8)==0x13cd18 &&
            c.r[31].w[0]==sites.parent_return && sp>=sites.bytes && !(sp&15) &&
            ram.range(sp-sites.bytes,sites.bytes) && serial(generation))
            frame={sp-sites.bytes,sp,parent.scope};
    } else if (pc==sites.ready) {
        frame.ready=frame.object && sp==frame.object && ram.u32(sp+sites.bytes-16)==sites.parent_return && ram.u32(sp+8)==sp;
        revoke();
        return false;
    } else if (pc==sites.leave && sp==frame.object) {
        frame={};
    } else {
        return false;
    }
    revoke();
    return true;
}

template<class Rows>
void Coordinator::observe_media(Cpu &c,std::uint32_t pc,SourceRam ram,MediaPage<Rows> &page) {
    const auto &menu=page.menu;
    const auto sp=c.r[29].w[0];
    if (update_extra_child(c,pc,ram,menu.sites,page.frame,page.generation)) page.child_pending=false;
    if (pc==menu.rows_ready) {
        const auto binding=media_binding(ram,page,false);
        // Initial entry and phase reinitialization save different framework returns.
        if (binding.object && c.r[16].w[0]==binding.object && std::uint64_t(sp)+64==binding.object &&
            (ram.u32(sp+8)==0x13cca4 || ram.u32(sp+8)==0x13ccdc)) {
            page.frame.mapped=false;revoke();
            const auto observed=page.read_rows(ram,page.frame.object);
            if (observed && serial(page.generation)) {
                page.rows=*observed;
                page.frame.mapped=true;
            }
        }
    }
    if (pc!=menu.draw_end) frame_boundary(ram);
    if (pc==menu.callbacks[3]) {
        page.evidence.clear_candidate();
        const auto binding=media_binding(ram,page);
        if (owner_==menu.owner && binding.object && c.r[5].w[0]==binding.object && c.r[31].w[0]==0x13cd50 &&
            std::uint64_t(sp)+48==binding.object) page.evidence.begin(binding,sp);
    } else if (pc==menu.draw_end) {
        const auto binding=media_binding(ram,page);
        if (owner_==menu.owner && binding.object && page.evidence.candidate()==binding && c.r[16].w[0]==binding.object+1040 &&
            std::uint64_t(sp)+32==page.evidence.marker() && ram.u32(sp+16)==0x13cd50) page.evidence.collect(binding,collection_token_);
        page.evidence.clear_candidate();
    }
}
void Coordinator::music_observe(Cpu &c,std::uint32_t pc,SourceRam ram) {
    observe_media(c,pc,ram,music_);
}
Coordinator::ReyvateilBinding Coordinator::reyvateil_binding(SourceRam ram) const {
    const auto o=reyvateil_frame_.object;const bool detail=framework_depth_==5,child=framework_depth_==4||detail;const unsigned phase=detail?4u:child?1u:0u;const auto parent=extra_binding(ram,ExtraChild::reyvateil);
    if ((framework_depth_!=3&&!child) || !reyvateil_frame_.matches(ram,::at1::source_ui::reyvateil_sites,parent.object,parent.scope)) return {};
    const auto &f=framework_[2];
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d5a6c||f.initial_stage!=0||ram.u32(o-16)!=0x2d5a6c||
       ram.u16(o)!=phase||ram.u16(o+2)!=phase||ram.u32(o+8)!=o||ram.u32(o+28)!=6||ram.u32(o+1032)!=(detail?3u:child?2u:1u))return {};
    if(child) {
        const auto &nested=framework_[3];
        if(nested.object!=o||std::uint64_t(nested.stack)+80!=o||nested.caller!=0x2d4ee0||nested.initial_stage!=1||!nested.scope||
           ram.u32(o-56)!=0x13cd18||ram.u32(o-96)!=0x2d4ee0||ram.u16(o+834)!=0)return {};
    }
    if(detail) {
        const auto &nested=framework_[4];
        if(nested.object!=o||std::uint64_t(nested.stack)+160!=o||nested.caller!=0x2d50b0||nested.initial_stage!=4||
           !nested.scope||reyvateil_detail_scope_!=nested.scope||ram.u32(o-144)!=0x13cd18||ram.u32(o-176)!=0x2d50b0||ram.u16(o+836)!=1)return {};
    }
    constexpr std::uint32_t cb[]={0x2d47e8,0x2d4920,0,0x2d4928};
    for(unsigned i=0;i<4;++i)if(ram.u32(o+12+4*i)!=cb[i])return {};
    constexpr std::uint32_t stages[]={0x2d4c8c,0x2d4f18,0x2d5110,0x2d5280,0x2d55bc,0x2d56bc};
    constexpr std::uint32_t updates[]={0x2d4dec,0x2d4fe8,0x2d51dc,0x2d5490,0x2d5668,0x2d58a8};
    for(unsigned i=0;i<6;++i)if(ram.u32(o+32+4*i)!=stages[i]||ram.u32(o+432+4*i)!=updates[i])return {};
    constexpr std::uint32_t actors[]={1,2,7},labels[]={0x9b1cb0,0x9b1cb8,0x9b1d00};
    const auto p=o+1452,level=ram.u32(o+7136);
    const auto root_popup=at1_source_ui::observe_popup(ram,p,{0x417c30,o+3612,{3,1,0x700,0x700,true,true},0,labels});
    if(!root_popup)return {};
    const std::uint32_t selected=root_popup->selection.row;
    if(ram[p+1070]!=(child?0:128)||ram[p+1071]!=128||ram[p+1072]!=0||ram.u32(p+1076)!=0x3f800000)return {};
    // The original updater maps ordinals to fixed actor IDs, unlike its compacting initializer.
    // Admit only the full, source-proven three-row layout; never reinterpret sparse rows.
    if(ram.u32(o+7076)!=selected||level>(selected==2?5u:10u))return {};
    for(unsigned i=0;i<3;++i)if(ram.u32(0x6f2028+4*actors[i])!=labels[i]||!ram.range(labels[i],1))return {};
    unsigned option=0;
    if(child) {
        constexpr std::uint32_t options[]={0xa3ad20,0xa3ad30,0xa3ad40};
        const auto q=o+2532;
        const auto popup=at1_source_ui::observe_popup(ram,q,{0x417c30,o+3636,{3,1,0x700,0x700,true,true},0,options});
        if(!popup)return {};
        option=popup->selection.row;
        if(ram[q+1070]!=(detail?0:128)||ram[q+1071]!=128||ram[q+1072]!=0||ram[q+1073]!=128||ram[q+1074]!=0||ram.u32(q+1076)!=0x3f800000)return {};
        for(unsigned i=0;i<3;++i)if(ram.u32(0xa3ad50+4*i)!=options[i])return {};
    }
    if(detail&&(option!=0||level!=0||ram.u32(o+4372)!=actors[selected]))return {};
    const auto resource=302+selected;
    if(ram.u32(0xc3ee20)!=resource||ram.u32(0xc3ee24)!=resource||!ram.u32(0xc3ee28)||ram.u32(0xc3ee28)>128)return {};
    return {{o,reyvateil_generation_,detail?framework_[4].scope:child?framework_[3].scope:f.scope,parent.phase},selected,level,resource,ram.u32(o+3616),ram.u32(o+3624),ram.u32(o+3632),phase,option};
}
void Coordinator::reyvateil_observe(Cpu &c,std::uint32_t pc,SourceRam ram) {
    const auto sp=c.r[29].w[0];
    if (update_extra_child(c,pc,ram,::at1::source_ui::reyvateil_sites,reyvateil_frame_,reyvateil_generation_)) reyvateil_detail_scope_=0;
    if(pc==0x2d5658) {
        reyvateil_detail_scope_=0;
        const auto o=reyvateil_frame_.object;
        if(o&&framework_depth_==5&&c.r[16].w[0]==o+1036&&std::uint64_t(sp)+224==o&&ram.u32(sp+8)==0x13cca4) {
            const auto &f=framework_[4];
            if(f.object==o&&std::uint64_t(f.stack)+160==o&&f.caller==0x2d50b0&&f.initial_stage==4&&ram.u16(o)==4)
                reyvateil_detail_scope_=f.scope;
        }
        revoke();
    } else if(pc==0x2d56ac&&c.r[2].sw[0]==1) {reyvateil_detail_scope_=0;revoke();}
    // Original update has hidden the option popup before any child dispatch.
    if(pc==0x2d5044)revoke();
    if(pc!=0x1345e8 && pc!=0x1348a4 && pc!=0x2d4b60)frame_boundary(ram);
    if(pc==0x2d4928) {
        extra_popup_={};
        reyvateil_draw_={};reyvateil_image_entered_=reyvateil_image_complete_=false;
        const auto b=reyvateil_binding(ram);
        if(owner_==Owner::reyvateil&&b.source.object&&c.r[5].w[0]==b.source.object&&c.r[31].w[0]==0x13cd50&&std::uint64_t(sp)+(b.phase==4?208u:b.phase?128u:48u)==b.source.object) {
            reyvateil_draw_=b;reyvateil_draw_frame_=collection_token_;reyvateil_draw_stack_=sp;reyvateil_draw_context_=c.r[4].w[0];
        }
    } else if(pc==0x1345e8) {
        const auto b=reyvateil_binding(ram);
        if(owner_==Owner::reyvateil&&b.source.object&&reyvateil_draw_==b&&reyvateil_draw_frame_==collection_token_&&std::uint64_t(sp)+96==reyvateil_draw_stack_&&
           c.r[31].w[0]==0x134ca0&&c.r[4].w[0]==reyvateil_draw_context_&&ram.u32(sp+16)==0x2d494c&&ram.u32(sp+80)==0x13cd50)
            reyvateil_image_entered_=true;
    } else if(pc==0x1348a4) {
        const auto b=reyvateil_binding(ram);
        if(reyvateil_image_entered_&&owner_==Owner::reyvateil&&b.source.object&&reyvateil_draw_==b&&reyvateil_draw_frame_==collection_token_&&std::uint64_t(sp)+176==reyvateil_draw_stack_&&
           c.r[18].w[0]==reyvateil_draw_context_&&ram.u32(sp+72)==0x134ca0&&ram.u32(sp+96)==0x2d494c&&ram.u32(sp+160)==0x13cd50)
            reyvateil_image_complete_=true;
        reyvateil_image_entered_=false;
    } else if(pc==0x2d4b60) {
        const auto b=reyvateil_binding(ram);
        if(owner_==Owner::reyvateil&&b.source.object&&reyvateil_draw_==b&&reyvateil_draw_frame_==collection_token_&&reyvateil_image_complete_&&
           c.r[17].w[0]==b.source.object&&std::uint64_t(sp)+64==reyvateil_draw_stack_&&ram.u32(sp+48)==0x13cd50) {
            reyvateil_collected_=b;reyvateil_collected_frame_=collection_token_;
        }
        reyvateil_draw_={};reyvateil_image_entered_=reyvateil_image_complete_=false;
    }
}
Coordinator::GrathnodeBinding Coordinator::grathnode_binding(SourceRam ram) const {
    const auto o=grathnode_frame_.object;const auto parent=extra_binding(ram,ExtraChild::grathnode);
    if (framework_depth_!=3 || !grathnode_frame_.matches(ram,::at1::source_ui::grathnode_sites,parent.object,parent.scope)) return {};
    const auto &f=framework_[2];
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d68cc||f.initial_stage!=0||ram.u32(o-16)!=0x2d68cc||
       ram.u16(o)!=0||ram.u16(o+2)!=0||ram.u32(o+8)!=o||ram.u32(o+28)!=1||ram.u32(o+1032)!=1)return {};
    constexpr std::uint32_t cb[]={0x2d658c,0x2d6620,0,0x2d663c};
    for(unsigned i=0;i<4;++i)if(ram.u32(o+12+4*i)!=cb[i])return {};
    if(ram.u32(o+32)!=0x2d66b4||ram.u32(o+432)!=0x2d66f0)return {};
    const auto q=o+1036,w=q+4,l=o+2192,g=l+16,category=ram.u16(q+1032),count=ram.u16(l+21550),selected=ram.u16(g+1088);
    if(ram.u32(q)!=2||ram.u32(q+1048)!=0x433770||!(ram.u32(q+1148)&1)||category<4||category>7||ram.u32(o+27888)!=category||
       ram.u16(w+1024)!=1||ram.u16(w+1026)!=8||ram.u16(w+1030)!=0||(ram.u16(w+1036)&256)==0)return {};
    for(unsigned i=0;i<8;++i)if((ram[w+i]&3)!=(i<4?0u:3u))return {};
    if(ram.u16(l+4)!=3||count>566||ram.u32(g)!=0x4207b0||ram.u32(g+12)!=10||ram.u32(g+16)!=4||
       ram.u32(g+20)!=4||ram.u32(g+24)!=count||ram.u32(g+32)!=3||ram.u32(g+36)!=l+2304||
       ram.u16(g+1082)!=count||ram.u16(g+1084)!=1||ram.u16(g+1086)!=0||(ram.u16(g+1094)&256)==0||
       (count?selected>=count:selected!=0))return {};
    const auto id=count?std::uint32_t(std::int32_t(std::int16_t(ram.u16(l+20416+2*selected)))):0xffffffffu;
    if((count&&id>=566)||ram.u32(o+27892)!=id)return {};
    return {{o,grathnode_generation_,f.scope,parent.phase},category,count,selected,id};
}
void Coordinator::grathnode_observe(Cpu &c,std::uint32_t pc,SourceRam ram) {
    const auto sp=c.r[29].w[0];
    update_extra_child(c,pc,ram,::at1::source_ui::grathnode_sites,grathnode_frame_,grathnode_generation_);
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
           c.r[16].w[0]==b.source.object+24880&&std::uint64_t(sp)+32==grathnode_evidence_.marker().stack&&ram.u32(sp+16)==0x13cd50) {
            grathnode_evidence_.collect(b,collection_token_);
        }
        grathnode_evidence_.clear_candidate();
    }
}
Coordinator::GalleryBinding Coordinator::gallery_binding(SourceRam ram,bool require_map) const {
    const auto o=gallery_frame_.object;const auto parent=extra_binding(ram,ExtraChild::gallery);
    if (framework_depth_!=3 || !gallery_frame_.matches(ram,::at1::source_ui::gallery_sites,parent.object,parent.scope)) return {};
    const auto &f=framework_[2];
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d766c||f.initial_stage!=0||ram.u32(o-16)!=0x2d766c||
       ram.u16(o)!=0||ram.u32(o+8)!=o||ram.u32(o+28)!=1||ram.u32(o+1032)!=1)return {};
    constexpr std::uint32_t cb[]={0x2d7128,0x2d7324,0,0x2d7340};
    for(unsigned i=0;i<4;++i)if(ram.u32(o+12+4*i)!=cb[i])return {};
    if(ram.u32(o+32)!=0x2d73e0||ram.u32(o+432)!=0x2d7424)return {};
    GalleryBinding result{{o,gallery_generation_,f.scope,parent.phase}};
    if(require_map) {
        if(!gallery_frame_.mapped||ram.u16(o+2)!=0||!gallery_map_matches(ram))return {};
        const auto g=o+1040,selected=ram.u32(o+4016);
        if(selected>=gallery_rows_.count||ram.u32(g)!=0x434ca0||ram.u32(g+12)!=10||ram.u32(g+24)!=gallery_rows_.count||
           ram.u32(g+28)!=1||ram.u32(g+36)!=o+3328)return {};
        const auto id=gallery_rows_.entries[selected].resource;
        if(id>32767||!ram.range(0xc3ee20,12)||ram.u32(0xc3ee20)!=id||ram.u32(0xc3ee24)!=id
           ||!ram.u32(0xc3ee28)||ram.u32(0xc3ee28)>128)return {};
        result.selected=selected;result.resource=id;result.overlay_hidden=(ram.u32(0xadea28)&32768)!=0;
    }
    return result;
}
bool Coordinator::gallery_map_matches(SourceRam ram) const {
    const auto observed=::at1::source_ui::observe_gallery_rows(ram,gallery_frame_.object);
    return observed && *observed==gallery_rows_;
}
void Coordinator::gallery_observe(Cpu &c,std::uint32_t pc,SourceRam ram) {
    const auto sp=c.r[29].w[0];
    update_extra_child(c,pc,ram,::at1::source_ui::gallery_sites,gallery_frame_,gallery_generation_);
    if(pc==0x2d7414) {
        const auto b=gallery_binding(ram,false);
        if(b.source.object&&c.r[16].w[0]==b.source.object+3916&&std::uint64_t(sp)+64==b.source.object&&
           (ram.u32(sp+8)==0x13cca4||ram.u32(sp+8)==0x13ccdc)) {
            gallery_frame_.mapped=false;revoke();
            const auto observed=::at1::source_ui::observe_gallery_rows(ram,gallery_frame_.object);
            if(observed&&serial(gallery_generation_)) {
                gallery_rows_=*observed;
                gallery_frame_.mapped=true;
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
           c.r[31].w[0]==0x134ca0&&c.r[4].w[0]==gallery_draw_context_&&ram.u32(sp+16)==0x2d7364&&ram.u32(sp+48)==0x13cd50)
            gallery_image_entered_=true;
    } else if(pc==0x1348a4) {
        const auto b=gallery_binding(ram);
        if(gallery_image_entered_&&owner_==Owner::gallery&&b.source.object&&gallery_evidence_.candidate()==b&&gallery_evidence_.marker().token==collection_token_&&std::uint64_t(sp)+144==gallery_evidence_.marker().stack&&
           c.r[18].w[0]==gallery_draw_context_&&ram.u32(sp+72)==0x134ca0&&ram.u32(sp+96)==0x2d7364&&ram.u32(sp+128)==0x13cd50)
            gallery_image_complete_=true;
        gallery_image_entered_=false;
    } else if(pc==0x2d73cc) {
        const auto b=gallery_binding(ram);
        if(owner_==Owner::gallery&&b.source.object&&gallery_evidence_.candidate()==b&&gallery_evidence_.marker().token==collection_token_&&!b.overlay_hidden&&gallery_image_complete_&&
           c.r[16].w[0]==b.source.object&&std::uint64_t(sp)+32==gallery_evidence_.marker().stack&&ram.u32(sp+16)==0x13cd50)
            gallery_overlay_complete_=true;
    } else if(pc==0x2d73d0) {
        const auto b=gallery_binding(ram);
        if(owner_==Owner::gallery&&b.source.object&&gallery_evidence_.candidate()==b&&gallery_evidence_.marker().token==collection_token_&&gallery_image_complete_&&(b.overlay_hidden||gallery_overlay_complete_)&&
           std::uint64_t(sp)+32==gallery_evidence_.marker().stack&&ram.u32(sp+16)==0x13cd50) {
            gallery_evidence_.collect(b,collection_token_);
        }
        gallery_evidence_.clear_candidate();gallery_image_entered_=gallery_image_complete_=gallery_overlay_complete_=false;
    }
}
void Coordinator::movie_observe(Cpu &c,std::uint32_t pc,SourceRam ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d6f30||pc==0x2d7018) {
        // Suspend before the native media call, even when it does not enter another framework.
        const auto b=media_binding(ram,movie_,false);
        if(b.object&&c.r[17].w[0]==b.object&&std::uint64_t(sp)+80==b.object&&ram.u32(sp+24)==0x13cd18) {
            if(pc==0x2d6f30&&c.r[2].w[0]==1){movie_.child_pending=true;revoke();}
            else if(pc==0x2d7018&&movie_.child_pending){movie_.child_pending=false;revoke();}
        }
    }
    observe_media(c,pc,ram,movie_);
}
void Coordinator::capture_extra_popup(const Cpu &c, SourceRam ram) {
    const auto sp = c.r[29].w[0], widget = c.r[16].w[0];
    const bool viewer = owner_==Owner::reyvateil;
    const auto binding = viewer ? reyvateil_draw_.source : extra_evidence_.candidate();
    const unsigned count = viewer ? 3 : 7;
    if (!binding.object || widget!=binding.object+(viewer && reyvateil_draw_.phase ? 2532 : 1452) ||
        c.r[17].w[0]!=count || ram[widget+1070]!=128 || ram.u32(widget+1076)!=0x3f800000) return;
    if (viewer) {
        // The root and option list use the same popup renderer. Its caller
        // must be this portrait draw, with the original 64-byte frame.
        const auto ret=ram.u32(sp+88);
        if (reyvateil_draw_.phase>1 || reyvateil_draw_frame_!=collection_token_ ||
            std::uint64_t(sp)+96+64!=reyvateil_draw_stack_ || reyvateil_binding(ram)!=reyvateil_draw_ ||
            ret<0x2d4930 || ret>0x2d4b60 || ram.u32(ret-8)!=(0x0c000000u | (0x2bec78u>>2))) return;
    } else if (binding!=extra_binding(ram) || std::uint64_t(sp)+176!=binding.object ||
               ram.u32(sp+88)!=0x2d41b4) return;
    const auto table = ram.u32(widget);
    // 2BEC78 measures the native row template into its stack, then repeats
    // that measurement at widget X, Y+i*pitch. The art ends before the gap.
    const int x = int(ram.u32(widget + 4)), y = int(ram.u32(widget + 8));
    const int width = int(ram.u32(table + 16)), height = int(ram.u32(table + 20));
    const int pitch = int(std::int16_t(ram.u16(sp + 6))) + 1;
    if (ram.u16(sp) || ram.u16(sp + 2) || width <= 0 || width > 640 ||
        height <= 0 || height > 448 || ram.u16(sp + 4) != unsigned(width) ||
        pitch != height + 1 || x < 0 || x > 640 - width || y < 0 || y > 448 - int(count-1)*pitch - height) return;
    extra_popup_.binding = binding;
    extra_popup_.count = count;
    if (viewer) extra_popup_.viewer = reyvateil_draw_;
    for (unsigned i = 0; i < count; ++i) {
        const int top = y + int(i)*pitch;
        extra_popup_.rows[i] = {x,top,x+width,top+height};
        extra_popup_.flags[i] = ram[widget + 28 + i];
    }
}
void Coordinator::extra_observe(Cpu &c,std::uint32_t pc,SourceRam ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d438c) {
        extra_session_.reset();extra_parent_scope_=0;
        const auto scope=extra_parent_scope(ram,sp);
        if(scope&&framework_depth_==1&&c.r[31].w[0]==0x2d3d0c&&sp>=2608&&!(sp&15)&&ram.range(sp-2608,2608)) {
            if(!serial(extra_generation_))return;
            extra_session_.begin(sp-2608,sp);extra_parent_scope_=scope;
        }
        revoke();
    } else if(pc==0x2d43e8) {
        extra_session_.mark_ready(extra_session_.object()&&sp==extra_session_.object()&&ram.u32(sp+2592)==0x2d3d0c&&ram.u32(sp+8)==sp);
        revoke();
    } else if(pc==0x2d43fc) {
        if(sp==extra_session_.object()){reset_extra();revoke();}
    } else if(pc==0x2d42b4||pc==0x2d4378) {
        if(extra_session_.object()&&c.r[16].w[0]==extra_session_.object()&&std::uint64_t(sp)+64==extra_session_.object()&&ram.u32(sp+8)==0x13cd18) {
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
        if(owner_==Owner::title_extra&&b.object&&extra_evidence_.candidate()==b&&c.r[16].w[0]==b.object+1452&&std::uint64_t(sp)+32==extra_evidence_.marker()&&ram.u32(sp+16)==0x13cd50){extra_evidence_.collect(b,collection_token_);}
        extra_evidence_.clear_candidate();
    }
}
} // namespace ps2::at1_desktop_pointer
