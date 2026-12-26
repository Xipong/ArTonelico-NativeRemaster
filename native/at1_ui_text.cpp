#include "at1_ui_text.hpp"
#include "at1_help_layout.hpp"
#include "ui/text/internal.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <cstdio>

namespace ps2::at1_ui_text {
using namespace detail;

// AOT event routing. Catalogue admission, guest scopes, composed strings and
// native ink each have a separate implementation under ui/text/.
bool observe(Cpu &c,std::uint32_t pc) {
    if(pc==0x12d638){save_slot_text(c);return false;}
    if(pc==0x12c320){save_slot_glyph(c);return false;}
    if(!state.configured)return false;
    switch(pc) {
    case 0x2c52e0:case 0x2c533c:case 0x2c5344:receipt_observe(c,pc);return false;
    case 0x2df5d4:case 0x2df600:case 0x2df6c8:case 0x2df6d0:salon_price_observe(c,pc);return false;
    case 0x1beaac:case 0x2db0d0:case 0x2db10c:
    case 0x19be8c:case 0x19bef8:case 0x2d942c:case 0x2d94a8:case 0x19bf4c:case 0x19bf84:case 0x19bf9c:
    case 0x19bfb4:case 0x19c010:case 0x19c018:pickup_observe(c,pc);return false;
    default:break;
    }
    if(const auto *edge=recipe_edge(pc)){capture_recipe_message(c,*edge);return false;}
    for(const auto &edge:crafting_headings)if(edge.call==pc) {
        capture_crafting_heading(c,edge);return false;
    }
    if(pc && pc==state.crafting_heading.retire) {
        if(c.r[29].w[0]==state.crafting_heading.sp && c.r[18].w[0]==state.crafting_heading.owner)
            state.crafting_heading={};
        return false;
    }
    if(pc==0x3145ec || pc==0x3167fc){commit_recipe_heading(c,pc);return false;}
    if(pc==0x314a58 || pc==0x316a90) {
        if(state.heading.owner==c.r[16].w[0]){state.heading={};state.heading_ready=false;}
        return false;
    }
    if(pc==state.recipe.retire && pc) {
        const auto &r=state.recipe;
        if(r.sp==c.r[29].w[0] && r.owner==c.r[recipe_edge(r.producer)->owner_register].w[0])state.recipe={};
        return false;
    }
    if(state.mode==at1_text::Mode::present && (pc==0x132e34 || pc==0x1324fc)){end(c,pc);return false;}
    if(pc==0x132c0c) {
        if(state.mode==at1_text::Mode::present)detail::metric(c,pc);
        return false;
    }
    if(pc!=0x132af0 && pc!=0x13233c)return false;
    auto o=object(c,pc);if(!span(o,180))return false;
    if(pc==0x13233c && (begin_reward_heading(c,o) || begin_song_description(c,o) ||
       begin_crafting_heading(c,o) || begin_recipe_heading(c,o) || begin_item_category(c,o)))return false;
    if(state.mode==at1_text::Mode::present)if(auto *b=find_copy(o)) {
        require(binding() && c.r[28].w[0]==0xa7ea70 && state.scopes.size()<64,
            "published UI copied-dialogue consumer binding drift; terminate session");
        ++stats.matched;state.targets[b->target].seen=true;
        state.scopes.push_back({c.r[29].w[0],o,b->pointer,b->pointer,pc==0x132af0?2176u:2160u,b->target,b->generation});
        if(pc==0x132af0)++stats.measurements;else ++stats.draws;
        return false; // core owns derived layout/advances; NEVER rewrite its pointer
    }
    auto i=find_source(ld32(o));if(i==state.targets.size())return false;auto &t=state.targets[i];
    ++stats.matched;t.seen=true;
    if(state.mode!=at1_text::Mode::present || t.format)return false;
    const bool help=state.proportional && pc==0x13233c && t.help_page<state.help_pages.size() &&
        at1_help_layout::draw_owner(c,o,state.help_pages[t.help_page].illustrated);
    const auto profile=pc==0x13233c ? profile_cell(c,t,o) : ProfileCell{};
    const auto fixed_rows=pc!=0x13233c?0u:profile.rows?profile.rows:
        skill_panel(t,o) && skill_card_draw(c,o)?skill_card_rows:items_card_draw(c,o)?items_card_rows:0u;
    const auto detail_box=pc==0x13233c ? detail_card_box(c,t,o) : std::optional<flow::Box>{};
    const auto box=detail_box?detail_box:help?std::optional<flow::Box>{}:profile.rows==1?
        flow::Box{profile.width*16,18*16,18*16,18*16,0}:direct_flow_box(t,o,fixed_rows);
    if(!binding() || c.r[28].w[0]!=0xa7ea70 || (!help && !box && !admission(t,o)) || state.scopes.size()>=64) {++stats.refusals;return false;}
    if(!t.pointer && !t.external && !ensure_published(c,pc))return false;
    if(!t.pointer){++stats.refusals;return false;}
    require(equal(t.pointer,t.target),"published UI translation drift; terminate session");
    Scope scope{c.r[29].w[0],o,t.source,t.pointer,pc==0x132af0?2176u:2160u,i};
    if(help) {
        const auto &page=state.help_pages[t.help_page];
        require(page.pointer && equal(page.pointer,page.layout.bytes),"published Help layout drift; terminate session");
        scope.pointer=page.pointer;scope.help_page=t.help_page;scope.help_columns=ld8(o+30);
        scope.help_cell=ld16(o+22);scope.help_gap=ld16(o+28);
        for(unsigned at=0;at<scope.help_layout.size();++at)scope.help_layout[at]=ld8(o+48+at);
    }
    if(box && !prepare_flow_scope(t,*box,scope,fixed_rows,bool(detail_box))) {
        if(!t.flow_refusal_logged) {
            t.flow_refusal_logged=true;
            std::fprintf(stderr,"[at1-ui] bounded flow refused source=%08x cols=%u width16=%u height16=%u cell16=%u/%u gap16=%u glyphs=%zu\n",
                t.source,unsigned(ld8(o+30)),box->width,box->height,box->cell_x,box->cell_y,box->gap,t.ordinary.size());
        }
        ++stats.refusals;return false;
    }
    if(profile.rows==1 && scope.flow) {
        scope.caption_anchor=ld32(o+8);
        st32(o+8,c.r[22].w[0]+profile.x*16);
    } else if(pc==0x13233c) {
        if(attack_caption_pass(c,o)) {
            if(!fit_attack_caption(c,t,scope)){++stats.refusals;return false;}
        } else (void)fit_centered_widget(c,t,t.original,scope); // optional, no guessed geometry or extra rejection
    }
    state.scopes.push_back(scope);
    if(help) {
        const auto &page=state.help_pages[t.help_page];
        st16(o+22,page.cell*16);st16(o+24,page.cell*16);st16(o+28,page.gap*16);
        st8(o+30,255); // explicit derived CR owns every row boundary
    }
    if(scope.flow)begin_flow_scope(state.scopes.back());
    st32(o,scope.pointer);if(pc==0x132af0)++stats.measurements;else ++stats.draws;
    return false;
}
bool metric(Cpu &c,std::uint32_t pc) {
    if(state.configured && state.mode==at1_text::Mode::present)detail::metric(c,pc);
    return false;
}
bool copied_dialogue(Cpu &c) {
    if(state.configured)detail::copied_dialogue(c);
    return false;
}
Counters counters(){return stats;}
void report() {
    auto seen=std::count_if(state.targets.begin(),state.targets.end(),[](auto &t){return t.seen&&!t.external;});
    std::fprintf(stderr,"[at1-ui] targets=%zu unique_seen=%zu matched=%llu measure=%llu draw=%llu metrics=%llu refusals=%llu templates=%llu published=%08x active_scopes=%zu\n",
        state.targets.size(),std::size_t(seen),(unsigned long long)stats.matched,(unsigned long long)stats.measurements,
        (unsigned long long)stats.draws,(unsigned long long)stats.metric_advances,(unsigned long long)stats.refusals,
        (unsigned long long)stats.deferred_templates,state.base,state.scopes.size());
}

} // namespace ps2::at1_ui_text
