#include "internal.hpp"
#include "../../at1_retail_elf.hpp"
#include "../../at1_help_layout.hpp"
#include "../../at1_status_panel.hpp"
#include "../../at1_story_controls.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <cstdio>

namespace ps2::at1_ui_text::detail {
decltype(state.metrics)::iterator glyph_metric(std::uint16_t pair) {
    const auto it=std::lower_bound(state.metrics.begin(),state.metrics.end(),pair,
        [](const auto &m,std::uint16_t key){return m.first<key;});
    return it!=state.metrics.end() && it->first==pair?it:state.metrics.end();
}
// Same ordinary-glyph adapter for all plain measured UI runs. Preserve
// authored CR and every pair, reserve the last complete glyph quad, and
// measure admitted font runs without replacing their native painter.
std::optional<std::vector<flow::Token>> plain_tokens(const Target &t,unsigned cell,
                                                    bool reserve_cell,flow::Wrap wrap) {
    std::vector<flow::Token> tokens;
    tokens.reserve(t.target.size()/2);
    for(std::size_t at=0;at+1<t.target.size();) {
        if(t.target[at]=='C' && t.target[at+1]=='R') {
            tokens.push_back({unsigned(at),2,0,0,0,0,false,false,true});at+=2;continue;
        }
        if(t.target[at]=='#' && flow::readable_wrap(wrap)) {
            const auto run=at1_story_controls::parse_alternate_font(t.target,at);
            const auto m=at1_story_controls::measure_alternate_font(run,100,cell);
            if(!m || !m->advance_fixed)return {};
            const auto size=unsigned(run.raw.size());
            flow::Token token{unsigned(at),size,m->advance_fixed,m->advance_fixed,m->columns};
            token.inline_object=true;
            // A CR inserted before the terminator would become font data.
            token.glue_right=t.target[at+size]>=128;
            tokens.push_back(token);at+=size;continue;
        }
        if(t.target[at]<128 || at+2>=t.target.size())return {};
        const auto pair=std::uint16_t(t.target[at]*256u+t.target[at+1]);
        const auto ch=at1_text::translated_glyph_scalar(pair);
        const auto m=glyph_metric(pair);
        if(ch && m==state.metrics.end())return {};
        const unsigned advance=m==state.metrics.end()?cell:unsigned(m->second.advance)*cell/24;
        if(!advance)return {};
        const bool space=ch==U' ' || pair==0x8140;
        const unsigned ink=space?0u:reserve_cell || m==state.metrics.end()?cell:
            unsigned((std::uint64_t(m->second.ink_right)*cell+23)/24);
        auto token=flow::glyph(unsigned(at),pair,ch,advance,ink);
        token.join_space=std::binary_search(t.join_offsets.begin(),t.join_offsets.end(),unsigned(at));
        tokens.push_back(token);
        at+=2;
    }
    if(flow::readable_wrap(wrap))
        flow::mark_russian_links(tokens,[&](unsigned at){return at1_text::translated_glyph_scalar(std::uint16_t(t.target[at]*256u+t.target[at+1]));});
    return tokens;
}

flow::Error plain_plan(const Target &t,unsigned cell,unsigned width,flow::Layout &out,
                       bool reserve_cell,flow::Wrap wrap,unsigned rows) {
    const auto tokens=plain_tokens(t,cell,reserve_cell,wrap);
    return tokens?flow::plan(t.target,*tokens,width,out,wrap,rows):flow::Error::input;
}
// All bounded static descriptions share the same strict/flexible phrase
// policy, including explicit NBSP hints, linking words and atomic quantities.
flow::Error readable_plan(const Target &t,unsigned cell,unsigned width,flow::Layout &out,
                          bool reserve_cell,unsigned rows) {
    const auto tokens=plain_tokens(t,cell,reserve_cell,flow::Wrap::readable);
    if(!tokens)return flow::Error::input;
    const auto error=flow::plan(t.target,*tokens,width,out,flow::Wrap::readable,rows);
    if(error!=flow::Error::none && !t.join_offsets.empty())
        return flow::plan(t.target,*tokens,width,out,flow::Wrap::readable_flexible,rows);
    return error;
}

bool plain_controls(const Target &t) {
    return std::none_of(t.controls.begin(),t.controls.end(),[](const auto &tag){return tag!="CR";});
}

void prepare_help_pages(std::span<const std::uint8_t> elf) {
    if(!state.proportional)return;
    require(!state.base && state.help_pages.empty(),"Help layout requires cold immutable UI pool");
    const auto read=[&](unsigned va) {
        require(RetailElf::contains_initialized(va, 4), "Help catalog outside bound ELF segment");
        return word(elf, RetailElf::file_offset + (va - RetailElf::guest_base));
    };
    namespace help=at1_help_layout;
    for(const auto section:help::sections)
    for(unsigned topic=0;topic<section.topics;++topic)for(unsigned page=0;page<help::pages_per_topic;++page) {
        const auto row=section.row(topic,page),source=read(row);
        if(!source)break;
        const auto index=indexed_row(state.static_sources,source);
        if(index==state.targets.size())continue;
        auto &t=state.targets[index];t.help_source=true;
        const bool illustrated=(read(row+4)&65535u)!=65535u;
        if(t.help_page!=~0u || t.format || t.external ||
           !plain_controls(t))continue;
        HelpPage result;result.illustrated=illustrated;
        const auto try_style=[&](unsigned cell,unsigned gap) {
            const auto height=illustrated?help::illustrated_height:help::plain_height;
            flow::Layout layout;
            const unsigned rows=height/((cell+gap)*16);
            const auto error=illustrated?readable_plan(t,cell*16,help::width,layout,true,rows):
                plain_plan(t,cell*16,help::width,layout,true,flow::Wrap::greedy,rows);
            if(error!=flow::Error::none || layout.lines*(cell+gap)*16>height)return false;
            result.cell=cell;result.gap=gap;result.layout=std::move(layout);return true;
        };
        if(illustrated) {
            // Same finite square-font roles and physical aperture used by the
            // illustrated producer; choose the largest complete measured run.
            // Compact control/inline-image pages retain their established path.
            for(const auto style:help::styles) {
                if(style.columns==help::stock.columns || style.columns>=24)
                    if(try_style(style.cell,style.gap))break;
            }
        } else try_style(help::stock.cell,help::stock.gap);
        if(!result.cell)continue;
        result.blob_offset=unsigned(state.blob.size());
        state.blob.insert(state.blob.end(),result.layout.bytes.begin(),result.layout.bytes.end());
        state.blob.resize((state.blob.size()+31)&~std::size_t(15),0);
        t.help_page=unsigned(state.help_pages.size());state.help_pages.push_back(std::move(result));
    }
}

// The recorded Skill panel is full-reveal, left-aligned, nine-column.
// Keep this role scoped to its authenticated source rows and geometry.
bool skill_panel(const Target &t,unsigned object) {
    return t.skill_description && !t.external && ld8(object+30)==9 && ld8(object+31)==255;
}
// The battle Skill-card description owns four 18px rows at a 24px
// pitch starting at y=83. Match its real descriptor and draw ancestry;
// another use of the same text must not acquire the extra space.
bool stock_description_style(unsigned o,unsigned cell,unsigned gap,unsigned columns) {
    return ld8(o+4)==16 && !ld16(o+20) && ld16(o+22)==cell*16 && ld16(o+24)==cell*16 &&
        !ld16(o+26) && ld16(o+28)==gap*16 && ld8(o+30)==columns && ld8(o+31)==255 && !ld16(o+48) &&
        ld16(o+174)==100 && ld16(o+176)==100;
}
bool skill_card_draw(const Cpu &c,unsigned object) {
    constexpr unsigned descriptor=0x436110;
    const auto sp=c.r[29].w[0];
    return !(sp&15u) && span(sp,2336) && object==sp+464 &&
        c.r[31].w[0]==0x117640 && c.r[21].w[0]==descriptor &&
        ld32(sp+2216)==0x1163f4 && ld32(sp+2256)==0x11907c &&
        ld32(sp+2272)==0x32a198 && ld32(sp+2328)==0x1cf524 &&
        ld32(descriptor)==0xc265b0 && ld16(descriptor+4)==13 && ld16(descriptor+6)==83 &&
        ld32(descriptor+12)==15 && ld32(descriptor+16)==0x609 && !ld32(descriptor+20) &&
        ld32(descriptor+24)==ld32(object) && ld32(object+8)==c.r[22].w[0]+13*16 &&
        ld32(object+12)==c.r[30].w[0]+83*16 &&
        stock_description_style(object,18,6,9);
}
// The same mode-0 detail sheet is drawn by inventory, shops and synthesis.
// Bind to the shared painter and its two saved copies of the live detail.
// The outer menus do not all keep their owner in s0 or at the same offset.
unsigned item_detail_owner(const Cpu &c) {
    constexpr unsigned widgets=0x421920;
    const auto sp=c.r[29].w[0];
    if((sp&15u) || !span(sp,2448) || c.r[31].w[0]!=0x117640 ||
       ld64(sp+2216)!=0x1163f4 || ld64(sp+2256)!=0x11907c || ld64(sp+2272)!=0x11e4e8 ||
       ld64(sp+2304)!=0x11e430 || ld64(sp+2336)!=0x2c6368)return 0;
    const auto caller=ld64(sp+2440),detail=ld64(sp+2224);
    if(caller>=kRamSize || (caller&3) || !RetailElf::contains_initialized(unsigned(caller)-8,8) ||
       ld32(unsigned(caller)-8)!=0x0c0b16b9 || // jal 2c5ae4
       detail>=kRamSize || (detail&3) || !span(unsigned(detail),148) || ld64(sp+2288)!=detail)return 0;
    const auto d=unsigned(detail);
    return ld32(d)==widgets && ld32(d+112)==widgets && ld32(d+96)==1 && !ld32(d+104)?d:0;
}
// Four authored 22px rows before the next text field at y=243.
bool items_card_draw(const Cpu &c,unsigned object) {
    constexpr unsigned descriptor=0x421ec0;
    return c.r[21].w[0]==descriptor && object==c.r[29].w[0]+464 && item_detail_owner(c) &&
        ld32(descriptor)==0xc265b0 && ld16(descriptor+4)==24 && ld16(descriptor+6)==151 &&
        ld32(descriptor+12)==15 && ld32(descriptor+16)==0x40d && !ld32(descriptor+20) &&
        ld32(descriptor+24)==ld32(object) && ld32(object+8)==c.r[22].w[0]+24*16 &&
        ld32(object+12)==c.r[30].w[0]+151*16 && stock_description_style(object,18,4,13);
}
// The menu and battle song cards have different level strides but the same
// name / right-aligned GD count / unit arrangement. The description widgets
// in these same lists do not own a level's number rail.
bool song_level_row(unsigned sp,unsigned w) {
    if(ld64(sp+2216)!=0x1163f4)return false;
    const auto row=[&](unsigned first,unsigned stride) {
        return w>=first && (w-first)%stride==0 && (w-first)/stride<4;
    };
    if(ld64(sp+2256)==0x31d164)return row(0x41be30+16*48,8*48);
    if(!span(sp,2344) || ld64(sp+2256)!=0x11907c || ld64(sp+2272)!=0x11e4e8 ||
       ld64(sp+2304)!=0x11e430 || ld64(sp+2336)!=0x2cbb08)return false;
    for(unsigned i=0;i<3;++i)
        if(row(ld32(0x891058+4*i)+46*48,7*48))return true;
    return false;
}

// Leave the row pitch and centre line to the original widget. The choice
// of face belongs to the column, not to the current numeric value.
constexpr flow::Box list_row(unsigned width,unsigned pitch=24,unsigned face=caption_height) {
    return {width,pitch*16,face,face,pitch*16-face};
}

// Type-15 defaults to 100 columns for a single line, regardless of the
// actual plate. Bound it by the neighbouring number, star or divider.
std::optional<flow::Box> detail_card_box(const Cpu &c,const Target &t,unsigned o) {
    const auto sp=c.r[29].w[0],w=c.r[21].w[0];
    if(!state.proportional || !state.flow_offset || t.external || t.format || t.help_source ||
       !plain_controls(t) || (sp&15u) || !span(sp,2288) || o!=sp+464 ||
       c.r[31].w[0]!=0x117640 || !span(w,96) || ld32(w)!=0xc265b0 || ld32(w+12)!=15 ||
       ld32(w+24)!=t.source || ld32(o)!=t.source || ld32(o+8)!=c.r[22].w[0]+ld16(w+4)*16u ||
       ld32(o+12)!=c.r[30].w[0]+ld16(w+6)*16u)return {};
    const unsigned left=ld16(w+4),peer=w+48;
    // On the shared Items sheet the naming credit ends at the portrait,
    // and each ingredient ends before its multiplication sign and count.
    constexpr unsigned credit=0x421bf0,ingredient=0x422010,step=4*48;
    const bool recipe=w>=ingredient && (w-ingredient)%step==0 && (w-ingredient)/step<4;
    if((w==credit || recipe) && t.controls.empty() && item_detail_owner(c)) {
        const unsigned cell=w==credit?16:18;
        if(ld32(w+16) || ld32(w+20)!=(w==credit?16u:0u) || !stock_description_style(o,cell,0,100) ||
           ld32(peer+12) || ld16(peer+4)<=left+4)return {};
        if(w==credit) {
            if(ld32(peer)!=0x413dd0 || ld16(peer+6)+20!=ld16(w+6))return {};
        } else if(ld32(peer)!=0x40cf80 || ld16(peer+6)!=ld16(w+6)+1)return {};
        if(recipe)return list_row((ld16(peer+4)-left-4)*16,22);
        return flow::Box{(ld16(peer+4)-left-2)*16,cell*16,cell*16,cell*16,0};
    }
    if(t.controls.empty() && !ld32(w+16) && !ld32(w+20) && stock_description_style(o,18,0,100)) {
        if(ld64(sp+2216)==0x1163f4 && ld64(sp+2256)==0x11907c) {
            // 324374 stores the song's ELF name directly in the first of
            // eight widgets per result row. The next Type 15 is the live
            // remaining-use count, not another 100-column text area.
            constexpr unsigned first_song=0x4a5268, song_stride=8*48;
            if(ld64(sp+2272)==0x3248c4 && ld32(0x3248bc)==0x0c046418 &&
               w>=first_song && (w-first_song)%song_stride==0 && (w-first_song)/song_stride<23 &&
               ld32(peer)==0xc265b0 && ld32(peer+12)==15 && ld16(peer+6)==ld16(w+6) &&
               ld16(peer+4)>left+4) {
                return list_row((ld16(peer+4)-left-4)*16,26);
            }
            // 30d5e0 bypasses the projected glyph loop for the selected slot.
            if(ld64(sp+2272)==0x30d5e8) {
                const auto width=selected_save_width(w);
                if(!width)return {};
                return flow::Box{width*16,18*16,18*16,18*16,0};
            }
            // Equipment reuses a single ruled strip for every slot. The
            // portrait and sockets have their own fields above/to the left.
            constexpr unsigned strip=0x436e90;
            if(ld64(sp+2272)==0x319f04 && w==strip+2*48 && ld32(strip)==0x41207c &&
               ld32(strip+12)==5 && ld32(strip+16)==314 && ld32(strip+5*48)==ld32(strip) &&
               ld32(strip+5*48+16)==ld32(strip+16) && left+4<ld32(strip+16))
                return list_row((ld32(strip+16)-left-4)*16,20);
        }
        const bool scrolling=ld32(sp+2216)==0x116480 && span(sp,2392) &&
            (ld32(sp+2280)==0x142658 || ld32(sp+2280)==0x1426b8) && ld32(sp+2352)==0x14278c;
        // Song Magic: a seven-widget row, with the current and maximum
        // charges in two separate Type-15 widgets either side of a slash.
        if(scrolling && ld32(sp+2384)==0x31bff0) {
            constexpr unsigned table=0x41c880,first=table+8*48,stride=7*48;
            const auto list=ld32(sp+2232);
            if(!span(list,24) || ld32(list)!=table || ld32(list+12)!=10 || ld32(list+16)!=6 ||
               ld32(list+20)!=7 || w<first || (w-first)%stride || (w-first)/stride>=10 ||
               ld32(peer)!=0xc265b0 || ld32(peer+12)!=15 || ld16(peer+6)!=ld16(w+6) ||
               ld32(w+96)!=0x40cfbc || ld32(w+108)!=0 || ld32(w+144)!=0xc265b0 ||
               ld32(w+156)!=15 || ld16(peer+4)<=left+4)return {};
            return list_row((ld16(peer+4)-left-4)*16);
        }
        unsigned inset=0;
        if(ld32(peer)==0x40ce90 && ld32(peer+12)==20) {
            const auto amount=static_cast<std::int32_t>(ld32(peer+16));
            if(amount < -128 || amount > 127)return {};
            if(scrolling && ld32(sp+2384)==0x31ae04 && ld16(peer+6)==ld16(w+6)+1) {
                const auto list=ld32(sp+2232);
                if(amount<0 || !span(list,24) || ld32(list+16)!=6)return {};
                // 31AE04 paints both the six crystal rows and the ten
                // synthesis rows. Only the latter include a fifth widget.
                const auto table=ld32(list),first=table+6*48;
                const bool synthesis=table==0x41f070;
                const unsigned rows=synthesis?10:6,stride=synthesis?5:4;
                if((!synthesis && table!=0x41e110) || ld32(list+12)!=rows || ld32(list+20)!=stride ||
                   w<first || (w-first)%(stride*48) || (w-first)/(stride*48)>=rows)return {};
                constexpr unsigned reserve=3*12+4; // up to 127, plus gutter
                if(ld16(peer+4)<=left+reserve)return {};
                return list_row((ld16(peer+4)-left-reserve)*16);
            }
            if(ld16(peer+6)!=ld16(w+6) || !song_level_row(sp,w))return {};
            // Four slots include the sign of a discount. Every level has
            // 32px of vertical room, even on the battle panel.
            constexpr unsigned reserve=4+4*12;
            if(ld16(peer+4)<=left+reserve)return {};
            return list_row((ld16(peer+4)-left-reserve)*16,32);
        } else if(ld32(sp+2216)==0x1163f4 && ld32(peer)==0x4138e4 && !ld32(peer+12) &&
                  ld16(peer+6)+1==ld16(w+6)) {
            // Only the compact plates share a baseline with their stars.
            inset=2;
        } else return {};
        const unsigned right=ld16(peer+4);
        if(right<=left+inset)return {};
        return flow::Box{(right-left-inset)*16,18*16,18*16,18*16,0};
    }
    // Both variants of the shared detail painter (31DBC4) reserve the
    // trailing portion of the plate for the crystal model.
    constexpr unsigned lists[]={0x41d8d0,0x41dc90};
    if(ld32(sp+2216)!=0x1163f4 || ld32(sp+2256)!=0x31dce0 ||
       !stock_description_style(o,18,6,7))return {};
    for(const auto list:lists) {
        if(w!=list+9*48)continue;
        const auto owner=ld32(sp+2232);
        if(!span(owner,2580) || ld32(owner+2576)!=list || !ld8(owner+40) ||
           ld32(list)!=0x411020 || ld32(list+12)!=14 || ld32(list+16)!=196 ||
           ld32(w+16)!=0x607 || ld32(w+20) || left!=10 || ld32(peer)!=0x41207c ||
           ld16(peer+4)!=7 || ld32(peer+16)!=134 || ld16(peer+6)!=ld16(w+6)+67)return {};
        const unsigned right=ld16(peer+4)+ld32(peer+16);
        return flow::Box{(right-left)*16,64*16,14*16,14*16,2*16};
    }
    return {};
}

// Status page 2 uses 100-column, one-line text objects on a 280px
// card. The stock Japanese left column is only 54px. Give the three
// preference rows their own wider label column and keep the age number,
// portrait and ruled paper fixed. Only the live panel may opt in.
ProfileCell profile_cell(const Cpu &c,const Target &t,unsigned o) {
    const auto sp=c.r[29].w[0],w=c.r[21].w[0];
    if(!state.proportional || t.external || t.format || t.help_source ||
       c.r[31].w[0]!=0x117640 || o!=sp+464 ||
       !((t.source>=0x94d388 && t.source<=0x94d3e0) || (t.source>=0xa29520 && t.source<=0xa2cc70) ||
         t.source==0xa79478))return {};
    const auto list=at1_status_panel::list(c,sp,w);
    if(!list || ld32(w)!=0xc265b0 || ld32(w+12)!=15 || ld32(w+24)!=t.source ||
       ld32(o+8)!=c.r[22].w[0]+ld16(w+4)*16u || ld32(o+12)!=c.r[30].w[0]+ld16(w+6)*16u)return {};
    const auto slot=(w-list)/48;
    if(slot==15 && ld32(list)==0x4111e0 && ld32(list+16)==292 && ld32(list+20)==347 &&
       ld32(w+4)==0x15001b && ld32(w+16)==0x40d && stock_description_style(o,18,4,13) &&
       t.source>=0xa297b0 && t.source<=0xa2cc70 && plain_controls(t))
        return {27,234,14}; // 14 rows at 22px from y=21 leave 18px below
    if((slot!=9 && (slot<20 || slot>25)) || ld32(list)!=0x411020 ||
       ld32(list+16)!=280 || ld32(list+20)!=160 || ld32(w+4)!=ld32(0x41b470+slot*48+4) ||
       !t.controls.empty() || !stock_description_style(o,18,0,100))return {};
    if(slot==9)return t.source==0x94d388 ? ProfileCell{11,56,1} : ProfileCell{};
    if(slot%2==0)return ld32(0x41b470+slot*48+24)==t.source ? ProfileCell{12,77,1} : ProfileCell{};
    // Only the matching likes/dislikes/dream field from a retail character.
    for(unsigned actor=0;actor<8;++actor)
        if(ld32(0x890bf8+actor*28+((slot-21)/2)*4)==t.source)return {94,174,1};
    return {};
}

// A stock plain multiline text object supplies a conservative aperture:
// nominal column width and the occupied source row envelope. No source
// string IDs, screen-resolution constants or skill-specific fixes. Owners
// with a proven panel rectangle (Help), dynamic choices, other controls,
// centered text and unverified style contracts stay with their own adapters.
std::optional<flow::Box> direct_flow_box(const Target &t,unsigned o,unsigned fixed_rows) {
    if(!state.proportional || !state.flow_offset || t.external || t.format || t.help_source ||
       (ld8(o+4)&15) || ld16(o+26) || ld16(o+174)!=100 || ld16(o+176)!=100)
        return {};
    const unsigned d=ld16(o+22),h=ld16(o+24),gap=ld16(o+28),n=ld8(o+30);
    unsigned stock_rows;
    if(plain_controls(t))stock_rows=flow::stock_plain_rows(t.original,n);
    else {
        // Only full-reveal static paragraphs with an authored line break.
        // A one-line list with a numbered suffix keeps its own title fit.
        if(fixed_rows || skill_panel(t,o) || ld8(o+31)!=255 ||
           std::find(t.controls.begin(),t.controls.end(),"CR")==t.controls.end())return {};
        stock_rows=flow::stock_rows(t.original,n,[&](std::size_t at) {
            const auto run=at1_story_controls::parse_alternate_font(t.original,at);
            const auto m=at1_story_controls::measure_alternate_font(run,100,d);
            return m && m->advance_fixed ? std::pair{unsigned(run.raw.size()),m->columns} : std::pair{0u,0u};
        });
    }
    const auto rows=fixed_rows?fixed_rows:stock_rows;
    if(d<16 || h<16 || n<2 || stock_rows<((fixed_rows || skill_panel(t,o))?1u:2u) || std::uint64_t(d)*n>640*16 ||
       std::uint64_t(h+gap)*rows>448*16)return {};
    return flow::Box{d*n,(h+gap)*rows,d,h,gap};
}

// The strict phrase layout always gets the first attempt. If no complete
// layout fits the actual card, soften ONLY author-supplied group joins,
// not words, punctuation, linking words or grouped decimal numbers.
// Prefer this complete text to a truncated description. Do not change size
// per selection or discard all semantic information in the fallback.
bool fit_skill_description(const Target &t,const flow::Box &box,flow::Fit &fit) {
    const auto pitch=std::uint64_t(box.cell_y)+box.gap;
    if(!pitch)return false;
    const auto rows=unsigned(std::min<std::uint64_t>(20,box.height/pitch));
    return flow::fit_box(box,[&](unsigned cell,flow::Layout &out){
        return readable_plan(t,cell,box.width,out,false,rows);
    },fit);
}

// Derive the largest common isotropic font for the installed family.
// Do not make all 35 bodies tiny because one exceptional paragraph needs
// more space. Compact only a run that cannot fit this shared font, with
// unchanged panel aperture/pitch and no lost content.
unsigned skill_flow_width(const flow::Box &box,unsigned columns,unsigned fixed_rows) {
    const std::array<unsigned,5> key{box.cell_x,box.cell_y,box.gap,columns,fixed_rows};
    if(const auto it=state.skill_flow_profiles.find(key);it!=state.skill_flow_profiles.end())return it->second;
    if(state.skill_flow_profiles.size()>=16)state.skill_flow_profiles.clear();
    const auto score=[&](unsigned cell) {
        unsigned complete=0;
        for(const auto &member:state.targets) {
            if(!member.live || member.external || member.format || !member.skill_description || !plain_controls(member))continue;
            const auto stock_rows=flow::stock_plain_rows(member.original,columns);
            const auto height=std::uint64_t(fixed_rows?fixed_rows:stock_rows)*(box.cell_y+box.gap);
            if(!stock_rows || height>448*16)continue;
            flow::Fit fit;
            auto candidate=flow::scale_role_cell(box,cell);
            candidate.height=unsigned(height);
            if(fit_skill_description(member,candidate,fit))++complete;
        }
        return complete;
    };
    const auto cell=flow::choose_common_role_width(box.cell_x,score);
    state.skill_flow_profiles.emplace(key,cell);
    return cell;
}
bool skill_excerpt(const Target &t,const flow::Box &box,flow::Fit &out) {
    const auto tokens=plain_tokens(t,box.cell_x,false,flow::Wrap::readable);
    const auto pair=at1_text::translated_glyph_cp932(U'…');
    const auto metric=glyph_metric(pair);
    if(!tokens || !pair || metric==state.metrics.end())return false;
    const std::array<std::uint8_t,2> bytes{std::uint8_t(pair>>8),std::uint8_t(pair)};
    const auto mark=flow::glyph(0,pair,U'…',unsigned(metric->second.advance)*box.cell_x/24,
        unsigned((std::uint64_t(metric->second.ink_right)*box.cell_x+23)/24));
    flow::Layout layout;
    if(!flow::description_excerpt(t.target,*tokens,box.width,box.height/(box.cell_y+box.gap),bytes,mark,layout,
                                  flow::Wrap::readable))return false;
    out={std::move(layout),box.cell_x,box.cell_y,box.gap,true};
    return true;
}

bool prepare_flow_scope(const Target &t,const flow::Box &box,Scope &scope,unsigned fixed_rows,bool detail_card) {
    const auto o=scope.object;
    const bool skill=skill_panel(t,o);
    const bool static_plain=!skill && ld8(o+31)==255;
    const bool list=detail_card && box.height>=20*16 && box.height==box.cell_y+box.gap;
    const unsigned role=detail_card?5u:skill?(fixed_rows?2u:1u):(fixed_rows?4u:static_plain?3u:0u);
    const std::array<unsigned,7> key{unsigned(scope.target),box.width,box.height,box.cell_x,box.cell_y,box.gap,role};
    auto it=state.flow_cache.find(key);
    if(it==state.flow_cache.end()) {
        if(state.flow_cache.size()>=128)state.flow_cache.clear();
        flow::Fit fit;
        auto profile=box;
        if(skill)profile=flow::scale_role_cell(box,skill_flow_width(box,ld8(o+30),fixed_rows));
        const auto rows=unsigned(std::min<std::uint64_t>(20,box.height/(std::uint64_t(box.cell_y)+box.gap)));
        const auto measured=[&](unsigned cell,flow::Layout &layout){
            return static_plain?readable_plan(t,cell,box.width,layout,false,rows):plain_plan(t,cell,box.width,layout);
        };
        std::shared_ptr<const flow::Fit> result;
        const auto at_size=[&](unsigned cell) {
            return flow::fit_box(flow::scale_role_cell(box,cell),measured,fit);
        };
        bool complete;
        if(skill)complete=flow::try_role_cells(box.cell_x,profile.cell_x,[&](unsigned cell) {
            return fit_skill_description(t,flow::scale_role_cell(box,cell),fit);
        });
        else if(list) {
            // The guest lays out a single 18px run. Use the actual slot
            // between adjacent rows, keeping the gutter and all glyphs.
            // Try a word break at the same size before a smaller style.
            complete=false;
            for(unsigned cell:{caption_height,14u*16,12u*16,11u*16,10u*16}) {
                if(cell>box.cell_y)continue;
                const unsigned lines=std::min(2u,box.height/cell);
                const flow::Box slot{box.width,box.height,cell,cell,0};
                if(flow::fit_box(slot,[&](unsigned size,flow::Layout &layout) {
                    return readable_plan(t,size,slot.width,layout,true,lines);
                },fit)) {complete=true;break;}
            }
        }
        else if(detail_card && rows==4)complete=flow::fit_box(box,measured,fit);
        else if(static_plain && fixed_rows==items_card_rows)
            complete=at_size(15*16) || at_size(13*16+8) || at_size(12*16);
        else complete=static_plain?flow::fit_static_panel(profile,measured,12*16,fit):flow::fit_box(profile,measured,fit);
        if(!complete && detail_card && rows==1) {
            // The compact quality label has only two stock cells before
            // the stars. Keep the line pitch and scale both axes together.
            complete=flow::fit_static_panel(flow::scale_role_cell(profile,12*16),measured,9*16,fit);
        } else if(!complete && detail_card) {
            // A long description can use a fifth line in the same aperture.
            auto compact=profile;
            compact.cell_x=compact.cell_y=12*16;
            compact.gap=12; // 0.75px; five complete rows in 64px
            complete=flow::fit_box(compact,[&](unsigned cell,flow::Layout &layout){
                return readable_plan(t,cell,compact.width,layout,false,5);
            },fit);
        }
        if(complete || (skill && fixed_rows && skill_excerpt(t,profile,fit))) {
            if(fit.excerpt)std::fprintf(stderr,"[at1-ui] skill description %08x exceeds shared profile; bounded Russian excerpt\n",t.source);
            result=std::make_shared<const flow::Fit>(std::move(fit));
        }
        it=state.flow_cache.emplace(key,std::move(result)).first;
    }
    if(!it->second)return false;
    unsigned slot=0;
    for(;slot<flow_slots;++slot)
        if(std::none_of(state.scopes.begin(),state.scopes.end(),[&](const auto &s){return s.flow && s.flow->slot==slot;}))break;
    if(slot==flow_slots)return false;
    const auto pointer=state.base+state.flow_offset+slot*flow_stride;
    const auto &bytes=it->second->layout.bytes;
    require(bytes.size()<=flow_stride && span(pointer,flow_stride),
            "UI derived flow scratch drift; terminate session");
    const auto *scratch=ram_access_range(pointer,bytes.size());
    require(std::all_of(scratch,scratch+bytes.size(),[](auto b){return b==0;}),
            "UI derived flow scratch drift; terminate session");
    const auto y=ld32(o+12);
    const auto stock_h=ld16(o+24);
    if(it->second->cell_y>stock_h)return false;
    const auto &fit=*it->second;
    const auto block=list?fit.layout.lines*fit.cell_y:fit.cell_y;
    const auto top=std::int64_t(y)+(int(stock_h)-int(block))/2;
    if(scope.frame==2160 && (top<0 || top>UINT32_MAX))return false;
    scope.pointer=pointer;
    scope.flow=FlowScope{it->second,slot,ld16(o+22),ld16(o+24),ld16(o+28),ld8(o+30),y,unsigned(top)};
    if(scope.frame==2160)
        std::copy_n(ram_access_range(o+48,scope.help_layout.size()),scope.help_layout.size(),scope.help_layout.begin());
    return true;
}
void begin_flow_scope(const Scope &scope) {
    const auto &fit=*scope.flow->fit;
    const auto o=scope.object;
    copy_to_ram(scope.pointer,fit.layout.bytes.data(),fit.layout.bytes.size());
    st16(o+22,fit.cell_x);st16(o+24,fit.cell_y);st16(o+28,fit.gap);
    if(scope.frame==2160)st32(o+12,scope.flow->top);
    st8(o+30,255); // the measured plan, never the guest column count, owns CR
    // Left-aligned direct draw: never use stale arrays from another source,
    // scale or plan. The scoped draw restores every original layout byte.
    if(scope.frame==2160)st16(o+48,0);
}

unsigned proportional_advance(unsigned cell,unsigned scale,unsigned advance) {
    return cell*scale*advance/2400;
}

// Measure ordinary glyphs only. The source pen advances proportionally but
// the last quad is a full cell. Callers must reserve any controls separately.
unsigned caption_width(const Target &t,unsigned cell,bool require_metrics) {
    unsigned width=cell;
    for(std::size_t i=0;i<t.ordinary.size();++i) {
        const auto at=t.ordinary[i];
        if((t.controls.empty() && at!=2*i) || at+1u>=t.target.size())return 0;
        const auto pair=std::uint16_t(t.target[at]*256u+t.target[at+1]);
        const auto m=glyph_metric(pair);
        if(require_metrics && m==state.metrics.end() && at1_text::translated_glyph_scalar(pair))return 0;
        if(i+1<t.ordinary.size())
            width+=state.proportional && m!=state.metrics.end()?proportional_advance(cell,100,m->second.advance):cell;
    }
    return width;
}

constexpr unsigned attack_template=0x4a3b28, attack_widget_stride=48;
constexpr unsigned attack_cell=20*16, attack_inset=27, attack_shadow_x=2, attack_max_width=640;
// Share one width policy between the plate producer and both type-16 text
// passes. The last glyph still has a full quad; the previous ones advance
// by the same fixed-point metrics used by 1321d4. Reserve the authored +2 px
// shadow offset symmetrically so the foreground keeps its original center.
AttackCaptionLayout attack_caption_layout(const Target &t) {
    const auto count=t.ordinary.size();
    if(t.external || t.format || !count || count>=100 || t.target.size()!=2*(count+t.controls.size())+1)return {};
    // Empty alternate-font runs (e.g. #0 before a title) have no advance.
    // The catalog already authenticated them; 1326a0 skips their ASCII bytes.
    for(const auto &tag:t.controls)if(tag.size()!=2 || tag.front()!='#')return {};
    const auto ink=caption_width(t,attack_cell,false);
    if(!ink)return {};
    const auto plate_width=[](unsigned ink) {
        // Original `320 - width/2` is integer. An even width keeps both caps
        // equidistant from the original anchor at every stage of the fade.
        return (((ink+31)/32)*2)+2*(attack_inset+attack_shadow_x);
    };
    // The banner's plate may grow with the caption, but its font is a
    // property of the attack-title role. Do not horizontally squash an
    // individual long name (height remained at the stock cell before).
    const auto plate=plate_width(ink);
    if(plate>attack_max_width)return {};
    return {plate,attack_cell,ink};
}

bool attack_caption_pass(const Cpu &c,std::uint32_t o) {
    const auto sp=c.r[29].w[0], w=c.r[21].w[0];
    return c.r[31].d[0]==0x117640 && (w==attack_template+attack_widget_stride || w==attack_template+2*attack_widget_stride) &&
           o==sp+656 && span(sp,2344) && ld64(sp+2216)==0x1163f4 && ld64(sp+2256)==0x11907c &&
           ld64(sp+2272)==0x11e4e8 && ld64(sp+2304)==0x11e430 && ld64(sp+2336)==0x2b99e4 &&
           ld32(0x2b99dc)==(0x0c000000|(0x11e3d4/4));
}
bool fit_attack_caption(const Cpu &c,const Target &t,Scope &s) {
    const auto sp=s.sp, o=s.object, w=c.r[21].w[0];
    const auto owner=ld64(sp+2288); // 11e444 saved s0 from 11e3d4, also saved by 11e3d4
    if(owner>=kRamSize || owner!=ld64(sp+2320) || !span(std::uint32_t(owner),128) || t.external ||
       ld32(owner)!=attack_template || ld32(owner+0x60)!=1 || ld32(owner+0x64)!=0x00010000 ||
       ld32(owner+0x6c)!=0x00030001 || ld32(owner+0x74)!=0x00030002 ||
       ld32(owner+0x70)!=t.source || ld32(owner+0x78)!=t.source || ld32(w+24)!=t.source || ld16(w+12)!=16)
        return false;

    const auto plan=attack_caption_layout(t);
    const auto plate_width=ld32(owner+0x68), x=ld32(o+8);
    const auto origin=(1728+ld16(owner+8))*16u;
    if(!plan.plate_width || plan.plate_width!=plate_width || ld16(owner+8)!=320u-plate_width/2 ||
       ld32(attack_template+16)!=plate_width || ld16(attack_template+attack_widget_stride+4)!=plate_width/2 ||
       ld16(attack_template+2*attack_widget_stride+4)!=plate_width/2+attack_shadow_x ||
       c.r[22].d[0]!=origin || x!=origin+ld16(w+4)*16u || ld16(o+22)!=attack_cell || ld16(o+24)!=attack_cell ||
       (ld8(o+4)&0xf)!=1 || ld16(o+26) || ld16(o+174)!=100 || ld16(o+176)!=100 || t.ordinary.size()>=ld8(o+30))
        return false;
    s.caption_anchor=x;s.caption_cell=attack_cell;
    // Keep stock centering/renderer; compensate its fixed-width estimate.
    st32(o+8,x+unsigned(t.ordinary.size())*plan.cell/2-plan.ink_width/2);
    return true;
}

void center_caption_height(Scope &s,unsigned height) {
    const auto o=s.object;
    s.caption_height=ld16(o+24);
    st32(o+12,ld32(o+12)+(s.caption_height-height)/2);
    st16(o+24,height);
}

void restore_caption(const Scope &s) {
    if(!s.caption_cell)return;
    st32(s.object+8,s.caption_anchor);
    st16(s.object+22,s.caption_cell);
    if(s.caption_height) {
        st32(s.object+12,ld32(s.object+12)-(s.caption_height-ld16(s.object+24))/2);
        st16(s.object+24,s.caption_height);
    }
}

// Collection's four catalogues populate the same ten Type-15 rows (2c6de0).
// The nominal 100 columns are a wrap threshold, not the available width.
bool fit_collection_field(const Cpu &c,const Target &t,Scope &s) {
    constexpr unsigned table=0x41fd00,first=table+6*48,stride=4*48;
    constexpr unsigned panel=0x436a70,label=panel+5*48,author=label+48;
    const auto w=c.r[21].w[0],sp=s.sp,o=s.object;
    const bool row=w>=first && w<first+10*stride && (w-first)%stride==0;
    if((!row && w!=label && w!=author) || !state.proportional || t.external || s.flow ||
       c.r[31].w[0]!=0x117640 || (sp&15) || !span(sp,2392) || o!=sp+464 ||
       ld32(w)!=0xc265b0 || ld32(w+12)!=15 || ld32(w+24)!=t.source || ld32(w+16) ||
       !stock_description_style(o,row?18:17,0,100) || ld32(o+8)!=c.r[22].w[0]+ld16(w+4)*16u ||
       ld32(o+12)!=c.r[30].w[0]+ld16(w+6)*16u)return false;
    unsigned left=ld16(w+4),right;
    if(row) {
        const auto list=ld32(sp+2232),number=w+48,rule=w+3*48;
        if(ld64(sp+2216)!=0x116480 || (ld64(sp+2280)!=0x142658 && ld64(sp+2280)!=0x1426b8) ||
           ld64(sp+2352)!=0x14278c || ld64(sp+2384)!=0x2c6dd4 || !span(list,24) ||
           ld32(list)!=table || ld32(list+12)!=10 || ld32(list+16)!=6 || ld32(list+20)!=4 ||
           ld32(number)!=0x40ce90 || ld32(number+12)!=20 || ld16(number+4)>=left ||
           ld32(rule)!=0x41207c || ld32(rule+12)!=5 || ld32(rule+16)>ld32(table+16))return false;
        right=ld16(rule+4)+ld32(rule+16);
        if(right>ld16(table+2*48+4))return false; // scrollbar arrow
    } else {
        // 2c688c publishes the author beside the naming prompt. Share the
        // space after the Item tab, with a 4px gutter and 8px outer inset.
        if(ld64(sp+2216)!=0x1163f4 || ld64(sp+2256)!=0x11907c || ld64(sp+2272)!=0x11e4e8 ||
           ld64(sp+2304)!=0x11e430 || ld64(sp+2336)!=0x2c65ac || ld32(panel)!=0x411020 ||
           ld32(panel+16)!=258 || ld32(label+4)!=0xa0072 || ld32(author+4)!=0xa00a4 ||
           ld32(label+24)!=0x94d7b8)return false;
        if(w==author)left=178;
        right=w==label?174:ld32(panel+16)-8;
    }
    if(right<=left || t.ordinary.empty())return false;
    if(row && state.flow_offset && t.controls.empty() && prepare_flow_scope(t,list_row((right-left)*16),s,0,true))
        return true;
    // Alternate-font runs (e.g. numbered secret cards) have their own
    // pixel advances independent of D. Never squeeze the number sprites.
    unsigned available=(right-left)*16;
    for(const auto &tag:t.controls) {
        if(!tag.starts_with('#'))return false;
        const auto bytes=std::span(reinterpret_cast<const std::uint8_t*>(tag.c_str()),tag.size()+1);
        const auto token=at1_story_controls::parse_alternate_font(bytes,0);
        const auto m=at1_story_controls::measure_alternate_font(token,100,ld16(o+22));
        if(!m || m->advance_fixed>=available)return false;
        available-=m->advance_fixed;
    }
    const auto units=caption_width(t,24,true);
    if(!units)return false;
    const unsigned cell=std::min(caption_height,available*24/units);
    if(!cell || (left==ld16(w+4) && cell==ld16(o+22)))return false;
    s.caption_anchor=ld32(o+8);s.caption_cell=ld16(o+22);
    center_caption_height(s,cell);
    st32(o+8,c.r[22].w[0]+left*16);st16(o+22,cell);
    return true;
}

// The unmeasured style-1 retail path subtracts count*D/2 (1325d0),
// but 1321d4 advances the translated glyphs proportionally. Correct its
// anchor for any bound, fully revealed single-line widget, not just
// attack names. A measured row already owns its width and must NOT shift.
// Attack passes retain their stricter plate/width owner and cannot reach
// this general adjustment through a failed/mismatched attack descriptor.
bool fit_centered_widget(const Cpu &c,const Target &t,std::span<const std::uint8_t> original,Scope &s) {
    if(!state.proportional || t.external || t.format || !t.controls.empty() || s.flow ||
       c.r[31].w[0]!=0x117640)return false;
    const auto o=s.object,sp=s.sp,w=c.r[21].w[0];
    if(!span(o,180) || !span(w,48) || !span(sp,2224) || (sp&15u) ||
       w==attack_template+attack_widget_stride || w==attack_template+2*attack_widget_stride ||
       ld32(w+24)!=t.source || ld32(o)!=t.source ||
       ld8(o+4)!=17 || ld8(o+31)!=255 || ld16(o+48) || ld16(o+26) ||
       ld16(o+174)!=100 || ld16(o+176)!=100)return false;
    const unsigned type=ld16(w+12);
    if((type!=15 && type!=16) || o!=sp+(type==15?464u:656u))return false;
    const unsigned cell=ld16(o+22),columns=ld8(o+30);
    const auto count=t.ordinary.size();
    if(!cell || cell>512 || !count || count>=columns || t.target.size()!=2*count+1 ||
       flow::stock_plain_rows(original,columns)!=1)return false;
    const auto anchor=ld32(o+8);
    const auto expected=std::int64_t(c.r[22].w[0])+std::int64_t(std::int16_t(ld16(w+4)))*16;
    if(expected<0 || expected>UINT32_MAX || anchor!=unsigned(expected))return false;
    auto width=caption_width(t,cell,true);
    if(!width)return false;
    unsigned fitted=cell;
    // The picture card repeats the catalogue title on a 165x22 ribbon.
    // 1326A0 counts double-byte glyphs across the whole string (not CR),
    // then 13232C resets each row to that same left edge. Centre the
    // widest visible line instead of letting the title cross the artwork.
    if(type==16 && w==0x436530 && ld32(w)==0xc265b0 && ld32(w+4)==0x009e0053 &&
       ld32(w-5*48)==0x4166d0 && ld16(0x4166d0+6)==165 && cell==14*16 &&
       ld16(o+24)==cell && !ld16(o+28) && ld32(o+12)==c.r[30].w[0]+158*16 &&
       span(sp,2344) && ld32(sp+2216)==0x1163f4 && ld32(sp+2336)==0x2f10ac &&
       state.flow_offset && anchor>=78*16 && anchor<=UINT32_MAX-count*cell/2 &&
       prepare_flow_scope(t,list_row(156*16,22,cell),s,0,true)) {
        const auto &fit=*s.flow->fit;
        const auto &layout=fit.layout;
        unsigned pen=0,extent=0;
        for(unsigned i=0;i<layout.offsets.size();++i) {
            if(i && layout.offsets[i]!=layout.offsets[i-1]+2)pen=0;
            const auto at=layout.offsets[i];
            const auto pair=std::uint16_t(layout.bytes[at]*256u+layout.bytes[at+1]);
            if(pair!=0x8140 && at1_text::translated_glyph_scalar(pair)!=U' ')
                extent=std::max(extent,pen+fit.cell_x);
            pen+=layout.advances[i];
        }
        const auto stock=count*fit.cell_x;
        s.caption_anchor=anchor;
        st32(o+8,unsigned(anchor+stock/2-extent/2));
        return true;
    }
    // Items and Song Magic center the name over a Type-25 strip. Reserve four
    // pixels on each side, including the final glyph quad, not just its ink.
    const unsigned plate=w-48;
    const bool item=w==0x421b00 && item_detail_owner(c) && ld32(plate)==0x4135b0;
    const bool song=(w==0x42e670+8*48 || w==0x42f420+8*48 || w==0x4301d0+8*48) &&
        span(sp,2280) && ld32(sp+2216)==0x1163f4 && ld32(sp+2256)==0x11907c &&
        ld32(sp+2272)==0x11e4e8 && span(ld32(sp+2224),4) && ld32(ld32(sp+2224))==w-8*48 &&
        (ld32(plate)==0x4135b0 || ld32(plate)==0x413600 || ld32(plate)==0x413650);
    const bool collection=w==0x436b30 && span(sp,2344) && ld32(sp+2216)==0x1163f4 &&
        ld32(sp+2336)==0x2c65ac && ld32(plate)==0x4114d0;
    if((item || song || collection) && type==16 && ld32(w)==0xc265b0 &&
       ld32(plate+12)==25 && ld32(plate+16)==258 && ld32(plate+20)==22 &&
       ld16(w+4)==ld16(plate+4)+ld32(plate+16)/2 && ld16(w+6)==ld16(plate+6)+(collection?1:2) &&
       ld32(o+12)==c.r[30].w[0]+ld16(w+6)*16u && ld16(o+24)==cell && cell==18*16) {
        const unsigned available=(ld32(plate+16)-8)*16;
        const auto units=caption_width(t,24,true);
        if(!units)return false;
        fitted=std::min(caption_height,available*24/units);
        if(fitted<9*16)return false;
        width=caption_width(t,fitted,true);
    }
    const auto stock=std::uint64_t(count)*fitted;
    if(width>stock || anchor>UINT32_MAX-(stock/2-width/2))return false;
    s.caption_anchor=anchor;
    if(!s.caption_cell)s.caption_cell=cell;
    if(fitted!=cell) {
        center_caption_height(s,fitted);
        st16(o+22,fitted);
    }
    st32(o+8,unsigned(anchor+stock/2-width/2));
    return true;
}

void metric(Cpu &c,std::uint32_t pc) {
    if(!state.proportional)return;
    const auto text=c.r[pc==0x1321d4?17:16].w[0],context=c.r[pc==0x1321d4?16:29].w[0];
    if(!span(text,180)||!span(context,64))return;
    if(auto *b=find_copy(text)) {
        require(pc!=0x132c0c && std::any_of(state.scopes.begin(),state.scopes.end(),[&](auto &s){return s.object==text&&s.copy_generation==b->generation;}),
            "UI copied-dialogue metric scope/threshold drift; terminate session");
        // Count the real ordinary consumer, but DO NOT set its advance: the
        // original core owns this derived word-layout and validates its tokens.
        const auto current=ld32(context+36);
        require(current>=b->pointer && std::uint64_t(current)+2<=std::uint64_t(b->pointer)+b->layout.size()-1 && equal_token(b->pointer,current,b->layout),
            "UI copied-dialogue metric pointer drift; terminate session");
        if(at1_text::translated_glyph_scalar(std::uint16_t(ld8(current)*256+ld8(current+1))))++stats.metric_advances;
        return;
    }
    auto start=ld32(text),current=ld32(context+36);
    for(const auto &scope:state.scopes)if(scope.object==text && scope.flow) {
        const auto &fit=*scope.flow->fit;
        const auto &layout=fit.layout;
        require(start==scope.pointer && equal_owned(scope.flow->layout_proof,start,layout.bytes) && equal_token(start,current,layout.bytes) &&
                ld16(text+22)==fit.cell_x && ld16(text+24)==fit.cell_y && !ld16(text+26) &&
                ld16(text+28)==fit.gap && ld8(text+30)==255 &&
                ld16(text+174)==100 && ld16(text+176)==100 && ld16(context+60)==100 &&
                c.r[15].w[0]==fit.cell_x && current>=start,
                "UI derived flow scope/geometry drift; terminate session");
        const auto at=std::lower_bound(layout.offsets.begin(),layout.offsets.end(),current-start);
        require(at!=layout.offsets.end() && *at==current-start,
                "UI derived flow metric token drift; terminate session");
        c.r[15].sd[0]=layout.advances[at-layout.offsets.begin()];
        if(at1_text::translated_glyph_scalar(std::uint16_t(ld8(current)*256u+ld8(current+1))))++stats.metric_advances;
        return;
    }
    for(const auto &scope:state.scopes)if(scope.object==text && scope.help_page!=~0u) {
        const auto &page=state.help_pages.at(scope.help_page);
        require(pc!=0x132c0c && start==page.pointer && equal_owned(page.layout_proof,start,page.layout.bytes) && equal_token(start,current,page.layout.bytes) &&
                ld16(text+22)==page.cell*16 && ld16(text+24)==page.cell*16 && !ld16(text+26) &&
                ld16(text+28)==page.gap*16 && ld8(text+30)==255 &&
                ld16(text+174)==100 && ld16(text+176)==100 && ld16(context+60)==100 &&
                c.r[15].w[0]==page.cell*16,"Help derived metric scope/geometry drift; terminate session");
        const auto offset=current-start;
        const auto at=std::lower_bound(page.layout.offsets.begin(),page.layout.offsets.end(),offset);
        require(current>=start && at!=page.layout.offsets.end() && *at==offset,
                "Help derived metric token drift; terminate session");
        c.r[15].sd[0]=page.layout.advances[at-page.layout.offsets.begin()];++stats.metric_advances;return;
    }
    const auto apply=[&](const Target &t) {
        require(equal_owned(t.target_proof,start,t.target) && equal_token(start,current,t.target),"published UI/choice buffer drift; terminate session");
        require(current>=start && std::binary_search(t.ordinary.begin(),t.ordinary.end(),current-start),"UI metric token provenance drift; terminate session");
        auto pair=std::uint16_t(ld8(current)*256+ld8(current+1));
        auto it=glyph_metric(pair);
        if(it==state.metrics.end())return; // Japanese/fullwidth glyph remains native.
        auto d=ld16(text+22),scale=ld16(context+60);
        require(d>0 && scale>0 && scale<=1000 && c.r[15].w[0]==std::uint32_t(d)*scale/100,"UI metric geometry/advance drift; terminate session");
        c.r[15].sd[0]=proportional_advance(d,scale,unsigned(it->second.advance));
        ++stats.metric_advances;
    };
    if(!state.composed_saved.empty() && start==state.composed_draw.pointer) {
        require(std::any_of(state.scopes.begin(),state.scopes.end(),[&](const auto &s){return s.composed_heading&&s.object==text;}),
                "Composed heading metric escaped its widget frame; terminate session");
        apply(state.composed_draw);return;
    }
    if(state.base && start>=state.base) {
        const auto row=indexed_row(state.static_blob_offsets,start-state.base);
        if(row!=state.targets.size()) {
            const auto &t=state.targets[row];
            if(t.live && t.pointer==start){apply(t);return;}
        }
    }
    if(const auto it=state.external_ranges.find(start);it!=state.external_ranges.end()) {
        const auto &t=state.targets[it->second];
        if(t.live && t.pointer && t.pointer==start && !t.format)apply(t);
    }
}
void end(Cpu &c,std::uint32_t pc) {
    const auto frame=pc==0x132e34?2176u:2160u;
    for(std::size_t i=state.scopes.size();i-- > 0;) {
        const auto &s=state.scopes[i];if(s.frame!=frame || s.sp!=c.r[29].w[0]+frame)continue;
        require(c.r[16].w[0]==s.object && ld32(s.object)==s.pointer,"UI scope object/pointer drift; terminate session");
        if(s.flow) {
            const auto &run=*s.flow;const auto &fit=*run.fit;
            require(equal(s.pointer,fit.layout.bytes) && equal(s.original,state.targets[s.target].original) &&
                    ld16(s.object+22)==fit.cell_x && ld16(s.object+24)==fit.cell_y &&
                    ld16(s.object+28)==fit.gap && ld8(s.object+30)==255,
                    "UI derived flow end drift; terminate session");
            st32(s.object,s.original);st16(s.object+22,run.d);st16(s.object+24,run.h);
            st16(s.object+28,run.gap);st8(s.object+30,run.columns);
            if(s.caption_anchor)st32(s.object+8,s.caption_anchor);
            if(frame==2160)st32(s.object+12,run.y);
            if(frame==2160)
                copy_to_ram(s.object+48,s.help_layout.data(),s.help_layout.size());
            fill_ram(s.pointer,0,fit.layout.bytes.size());
        } else if(s.help_page!=~0u) {
            const auto &page=state.help_pages.at(s.help_page);
            require(equal(s.pointer,page.layout.bytes) && equal(s.original,state.targets[s.target].original) &&
                    ld8(s.object+30)==255,"Help derived scope buffer drift; terminate session");
            st32(s.object,s.original);st8(s.object+30,s.help_columns);
            st16(s.object+22,s.help_cell);st16(s.object+24,s.help_cell);st16(s.object+28,s.help_gap);
            copy_to_ram(s.object+48,s.help_layout.data(),s.help_layout.size());
        } else if(s.copy_generation) {
            auto *b=find_copy(s.object);
            require(b && b->generation==s.copy_generation,"UI copied-dialogue scope generation drift; terminate session");
        } else if(s.composed_heading) {
            require(equal(s.pointer,state.composed_draw.target) && state.composed_draw.pointer==s.pointer &&
                    state.composed_saved.size()==state.composed_draw.target.size(),"Composed heading scoped bytes drift; terminate session");
            st32(s.object,s.original);
            restore_caption(s);
            copy_to_ram(s.pointer,state.composed_saved.data(),state.composed_saved.size());
            state.composed_saved.clear();state.composed_draw={};
        } else {
            require(equal(s.pointer,state.targets[s.target].target),"UI scoped immutable buffer drift; terminate session");
            st32(s.object,s.original);
            restore_caption(s);
        }
        state.scopes.erase(state.scopes.begin()+i);return;
    }
}

} // namespace ps2::at1_ui_text::detail

namespace ps2::at1_ui_text {
using namespace detail;

void size_choice_caption(Cpu &c) {
    // 18be88 and 18bf30 both use 75 + 20 * (max_bytes / 2). At 28 cells
    // the stock right anchor (630 - width) is negative. Only remeasure rows
    // which would take the group off screen. Keep the retail maximum, row
    // stores, selection order and anchor calculation together.
    constexpr unsigned pitch=20,chrome=75,inset=10,max_cells=(640-2*inset-chrome)/pitch;
    const auto bytes=c.r[2].d[0];
    if(bytes<=2*max_cells || !state.configured || !state.proportional ||
       state.mode!=at1_text::Mode::present || c.r[28].d[0]!=0xa7ea70 || c.r[31].d[0]!=0x18be60 ||
       ld32(0x18be58)!=0x0c0f5c19 || ld32(0x18be60)!=0x00021400)return;
    const auto desc=c.r[17].w[0],group=c.r[21].w[0],row=c.r[18].w[0],ptr=c.r[7].w[0];
    if(!span(desc,1111) || ld8(desc+1110) || group>=20 || group>=ld16(desc+0x330) ||
       row>=9 || c.r[16].d[0]!=row+1 || c.r[20].d[0]!=desc+16+group*40 ||
       ld32(c.r[20].w[0]+row*4)!=ptr)return;
    const auto it=state.external_ranges.find(ptr);
    if(it==state.external_ranges.end())return;
    const auto &t=state.targets[it->second];
    if(!t.live || !t.external || !t.generation || t.pointer!=ptr || !t.controls.empty() ||
       t.ordinary.size()>=100 || bytes!=2*t.ordinary.size() || t.target.size()!=bytes+1 ||
       !equal_owned(t.target_proof,ptr,t.target) || !equal(t.source,t.original) || !binding())return;
    // The type-15 selector label at 73b2e0 + 144 defaults to an 18 px cell.
    constexpr unsigned label=0x73b370;
    if(ld32(label)!=0x411100 || ld32(label+4)!=0x2000a || ld16(label+12)!=15 ||
       ld32(label+16) || ld32(label+20))return;
    const auto extent=caption_width(t,18*16,true);
    if(!extent || extent>(chrome+pitch*max_cells-2*inset)*16)return;
    c.r[2].d[0]=2*std::min(max_cells,(extent+pitch*16-1)/(pitch*16));
}

void size_attack_caption(Cpu &c) {
    // 2b9850 has calculated the original width from the original string.
    // Feed just the replacement width into its original anchor/plate/text
    // setup; no guest pointers, template bytes or animation state are edited here.
    const auto sp=c.r[29].w[0], owner=c.r[17].w[0], source=c.r[20].w[0];
    if(!state.configured || state.mode!=at1_text::Mode::present || c.r[28].d[0]!=0xa7ea70 ||
       !span(sp,48) || !span(owner,128) || c.r[31].d[0]!=0x2b987c || ld64(sp+40)!=0x2b9930 ||
       ld32(0x2b988c)!=0x00109843 || ld32(0x2b9928)!=0x0c0ae614 || !binding())return;
    const auto row=find_source(source);
    if(row==state.targets.size())return;
    const auto &t=state.targets[row];
    if(c.r[16].d[0]!=2*attack_inset+20*((t.original.size()-1)/2))return;
    if(const auto layout=attack_caption_layout(t); layout.plate_width)
        c.r[16].d[0]=layout.plate_width;
}
bool help_measure_admitted(std::uint32_t object) {
    const auto index=find_source(ld32(object));
    return index<state.targets.size() && admission(state.targets[index],object);
}
bool has_illustrated_help_plan(std::uint32_t source) {
    if(!state.proportional || !state.configured || state.mode!=at1_text::Mode::present || !binding())return false;
    const auto index=find_source(source);
    if(index==state.targets.size())return false;
    const auto page=state.targets[index].help_page;
    return page<state.help_pages.size() && state.help_pages[page].illustrated;
}

} // namespace ps2::at1_ui_text
