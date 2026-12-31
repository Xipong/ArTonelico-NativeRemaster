#pragma once

#include "ps2/memory.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_hud_source.hpp"
#include "at1_screen_source.hpp"
#include "at1_ui_coordinates.hpp"
#include "at1_window_ui.hpp"
#include "ps2/cpu.hpp"
#include "ps2/fpu.hpp"
#include <array>
#include <cstdint>
#include <cstring>

namespace ps2::at1_battle_hud {
// Screen coordinates are 12.4 GS XYZ, still in the original 640-wide raster.
// Undo the 4/3 present stretch about its right edge, not the panel's edge.
inline std::uint64_t right_xyz(std::uint64_t xyz) noexcept {
    return ::at1::ui_coordinates::source::wide_gs_xyz(xyz, ::at1::ui_coordinates::source::Anchor::right);
}

namespace detail {
inline constexpr std::uint32_t hp_list = 0x4a2d78, hp_mp_list = 0x4a2f28;
inline constexpr std::uint32_t frame_atlas = 0x49d7c8;
constexpr bool stack(std::uint32_t sp, unsigned bytes) noexcept {
    return sp && !(sp & 15) && sp <= kRamSize - bytes;
}
struct Row { std::uint32_t source; std::uint16_t type; };

// Retail list 2F416C -> 119060. The five frame sprites and animated bars
// share this one horizontal chart. The enemy-selection sprites do not.
inline constexpr unsigned harmonics_list=0x4a28f8;
inline constexpr std::array harmonics_rows{
    Row{0x49d5b8,5}, Row{0x49d61c,5}, Row{0x49d608,5}, Row{0x49d568,0},
    Row{0x49d630,0}, Row{0x49d57c,0}, Row{0x49d57c,3}, Row{0x49d5b8,5},
    Row{0x49d5f4,5}, Row{0x49d590,0}, Row{0x49d5a4,0}, Row{0x49d5cc,0},
    Row{0x49d5cc,0}, Row{0x49d5cc,0}, Row{0x49d5cc,0}, Row{0x49d644,0},
};

inline unsigned harmonics_source(const Cpu &c,const screen_source::Draw &draw) noexcept {
    constexpr std::uint64_t left_atlas=0xadeae0+783*320, right_atlas=0xadeae0+784*320;
    const auto image=draw.texture.image.object;
    if(image!=left_atlas && image!=right_atlas)return 0;
    const auto sp=c.r[29].w[0];
    if(!stack(sp,2464))return 0;
    unsigned desc, list, type;
    if(ld64(sp+48)==0x114a70 && ld64(sp+80)==0x118b90) {
        desc=ld32(sp+40);list=sp+2320;type=0;
    } else if(ld64(sp+64)==0x116940 && ld64(sp+2296)==0x1163f4) {
        desc=ld32(sp+40);list=sp+2304;type=5;
    } else if(ld64(sp+88)==0x11477c && ld64(sp+128)==0x1147c8 && ld64(sp+160)==0x1167ec) {
        desc=ld32(sp+56);list=sp+2400;type=3;
    } else return 0;
    if(ld64(list+32)!=0x11907c || ld64(list+48)!=0x2f41b8 || desc<harmonics_list ||
       (desc-harmonics_list)%48 || (desc-harmonics_list)/48>=harmonics_rows.size())return 0;
    const auto row=harmonics_rows[(desc-harmonics_list)/48];
    const auto expected=row.source>=0x49d630 ? right_atlas : left_atlas;
    return row.type==type && ld32(desc)==row.source && ld16(desc+12)==type && image==expected ? row.source : 0;
}
inline constexpr std::array rows{
    Row{frame_atlas,11}, Row{0x49d970,0}, Row{0x49da10,0}, Row{0x49da60,20},
    Row{0x49db28,0}, Row{0x49da60,20}, Row{0x49d87c,0}, Row{0xc265b0,42},
    Row{0x49da24,0}, Row{0x49da60,20}, Row{0x49db28,0}, Row{0x49da60,20},
    Row{0x49d87c,0}, Row{0xc265b0,42},
};

// From the live 1163B0 list frame: list wrapper -> status card -> four-card
// party HUD -> battle draw. The pre-format native producer and the retained
// sprite observers share this owner, without depending on dead child frames.
inline bool owns_list(std::uint32_t sp, std::uint32_t descriptor, unsigned type) noexcept {
    if (descriptor < hp_list || descriptor >= hp_mp_list + rows.size()*48 ||
        !stack(sp, 152) || ld64(sp+32)!=0x11907c || ld64(sp+48)!=0x2b8d70 ||
        ld64(sp+72)!=0x2b9264 || ld64(sp+144)!=0x1cf4a0)
        return false;
    const auto base = descriptor >= hp_mp_list ? hp_mp_list : hp_list;
    const auto count = base == hp_mp_list ? rows.size() : 8;
    const auto offset = descriptor - base;
    if (offset%48 || offset/48 >= count || rows[offset/48].type != type ||
        ld32(base+16)!=124 || ld32(base+20)!=(base==hp_mp_list ? 76u : 52u) || ld32(base+count*48))
        return false;
    // Verify the whole list shape. HP/MP values, live atlas entry indices,
    // tint, shared texture handles, and bar animation fields can change.
    for (unsigned i=0; i<count; ++i) {
        const auto row = base+i*48;
        if (ld32(row)!=rows[i].source || ld16(row+12)!=rows[i].type) return false;
    }
    return true;
}

inline bool owns(std::uint32_t sp, std::uint32_t descriptor, unsigned type) noexcept {
    return stack(sp,2376) && ld64(sp+2216)==0x1163f4 && owns_list(sp+2224,descriptor,type);
}

// 1fdd0 (type 11) retains its original descriptor in saved s5 and its
// generated frame arguments in the exact parent-local object at +272.
inline bool frame(std::uint32_t sp) noexcept {
    return stack(sp, 224+2376) && ld64(sp+216)==0x11715c &&
           ld32(sp+36)==sp+224+272 && ld32(sp+224+272)==frame_atlas &&
           owns(sp+224,ld32(sp+184),11);
}

inline bool stretched_frame(std::uint32_t sp, std::uint32_t sprite) noexcept {
    // 11fbf0 sets frame argument byte +35 to 1: 11fdd0 then selects
    // 120cec, which stretches the five non-corner quads through
    // 1158f0 (32-byte frame) -> 114ccc (80-byte frame).
    if (sprite<frame_atlas+20 || sprite>frame_atlas+140 ||
        !stack(sp,112+224+2376) || ld64(sp+64)!=0x115928) return false;
    unsigned piece;
    switch (ld64(sp+96)) {
    case 0x120d88: piece=4; break; // center
    case 0x120db8: piece=1; break; // top
    case 0x120de8: piece=7; break; // bottom
    case 0x120e18: piece=3; break; // left
    case 0x120e48: piece=5; break; // right
    default: return false;
    }
    return sprite==frame_atlas+20*piece && frame(sp+112) && ld8(sp+112+224+272+35)==1;
}
} // namespace detail

// Preserve the two ornaments at their authored scale. Extend the track
// between them in the same chart as its fills and level markers.
template<class Submit>
bool submit_harmonics(Cpu &c,const screen_source::Draw &draw,Submit submit) {
    namespace coord=::at1::ui_coordinates::source;
    const auto scale=::at1::camera::active_x_scale();
    if(scale<=0.f || scale>=1.f || draw.count!=2 || !draw.textured || !draw.fixed_uv || draw.canvas || draw.paint ||
       draw.topology!=scene_source::WorldTopology::rectangle ||
       draw.hud)return false;
    const auto source=detail::harmonics_source(c,draw);
    if(!source)return false;
    const auto &a=draw.vertices[0],&b=draw.vertices[1];
    if(a.x>=b.x || b.x>65535 || a.z!=b.z || a.rgba!=b.rgba)return false;

    constexpr int units=coord::gs_units, origin=coord::gs_origin_x*units;
    constexpr int cap=96*units, center=coord::width*units-2*cap;
    constexpr int first=origin+cap, last=first+center;
    const auto extra=-coord::original_x(0.,coord::Anchor::center,scale)*units;
    if(extra>=origin)return false;
    const auto reach=1+int(extra); // cover the fractional viewport edge
    const auto position=[&](int x) {
        const auto across=std::clamp(x-first,0,center);
        return x-reach+across*(2*std::int64_t(reach))/center;
    };
    if(position(int(a.x))<0 || position(int(b.x))>65535)return false;
    const auto texel=[&](unsigned x) {
        return unsigned(std::int64_t(a.u)+(std::int64_t(b.u)-a.u)*(x-a.x)/(b.x-a.x));
    };
    // The widened chart exposes the subpixels after the final stock
    // texel center. Keep taps in the complete authored tile, even when a
    // cap divides it in two or the mirrored writer adds a repeat period.
    auto tile=draw;
    screen_source::bound_sprite_cell(tile,ld16(source+2),ld16(source+4),ld16(source+6),ld16(source+8));
    const auto emit=[&](unsigned left,unsigned right) {
        auto part=tile;
        part.hud.reset(); // the canonical sprite bounds describe the unsplit source
        part.vertices[0].x=unsigned(position(int(left)));
        part.vertices[1].x=unsigned(position(int(right)));
        part.vertices[0].u=texel(left);
        part.vertices[1].u=texel(right);
        submit(c,part);
    };
    auto left=a.x;
    for(unsigned seam:{first,last}) if(left<seam && seam<b.x) {
        emit(left,seam);left=seam;
    }
    emit(left,b.x);
    return true;
}

inline bool panel(std::uint32_t sp, std::uint32_t sprite) noexcept {
    using namespace detail;
    // All admitted frame pieces, type-0 labels and name indices belong to
    // this atlas range. Other UI producers do not need a battle stack walk.
    if (sprite<frame_atlas || sprite>0x49db28u) return false;
    if (sprite==frame_atlas && frame(sp)) return true; // inline middle/side XYZ
    if (stretched_frame(sp,sprite)) return true;
    if (!stack(sp,96) || ld64(sp+48)!=0x114a70) return false;
    const auto consumer = ld64(sp+80);
    if (consumer==0x118b90) {
        const auto descriptor = ld32(sp+40);
        if (!owns(sp+96,descriptor,0)) return false;
        const auto index = static_cast<std::int16_t>(ld16(descriptor+8));
        // Only the character-name row has a live atlas selector; 10 is the
        // original special name. Indices 8/9 belong to the HP/MP labels.
        const bool valid_index = ld32(descriptor)==0x49d970
            ? ((index>=0 && index<8) || index==10) : index==0;
        return valid_index && sprite==ld32(descriptor)+20u*index;
    }
    // Both frame routes issue corners through the shared 114a28 -> 1147e8.
    unsigned corner;
    switch (consumer) {
    case 0x120e94: corner=0; break;
    case 0x120eb4: corner=2; break;
    case 0x120ed4: corner=6; break;
    case 0x120ef4: corner=8; break;
    default: return false;
    }
    return sprite==frame_atlas+20*corner && frame(sp+96);
}

inline bool number_frame(std::uint32_t sp) noexcept {
    // 119a94(4224) -> 119a54(16) -> 11a870(64) -> 11b958(48).
    return detail::stack(sp,4352+2376) && ld64(sp+4216)==0x119a88 && ld64(sp+4224)==0x11a8f4 &&
           ld64(sp+4296)==0x11ba08 && ld64(sp+4336)==0x118248;
}
inline bool number(std::uint32_t sp) noexcept {
    return number_frame(sp) && detail::owns(sp+4352,ld32(sp+4280),20);
}
inline constexpr unsigned burst_sign=0x4a2c28+4*48;
inline constexpr unsigned burst_base=burst_sign-4*48;
inline bool burst_shape() noexcept {
    constexpr unsigned base=burst_base;
    if (ld32(base+6*48)) return false;
    constexpr std::array burst_rows{
        detail::Row{0x49d698,5}, detail::Row{0x49d6ac,5}, detail::Row{0x49d670,0},
        detail::Row{0x49d684,0}, detail::Row{0x49d7a0,0}, detail::Row{0x49d6d8,20},
    };
    for (unsigned i=0; i<burst_rows.size(); ++i)
        if (ld32(base+i*48)!=burst_rows[i].source || ld16(base+i*48+12)!=burst_rows[i].type) return false;
    return true;
}
inline bool burst_list(std::uint32_t sp, std::uint32_t descriptor) noexcept {
    return (descriptor==burst_sign || descriptor==burst_sign+48) && detail::stack(sp,104) &&
        ld64(sp+32)==0x11907c && ld64(sp+48)==0x2f5034 && ld64(sp+80)==0x2f58b8 && burst_shape();
}

inline constexpr unsigned party_offset=0xca170, burst_offset=0xdd1d4, charge_offset=0xddcf0;

// 2F5898 admits the handle. 2F4FEC then obtains the active battle via
// 1D3534 and tests its visibility byte before issuing the Burst list.
inline bool burst_visible(unsigned burst) noexcept {
    constexpr unsigned visibility=0x1260e0+28199;
    if (ld32(burst)==UINT32_MAX) return false;
    const auto active=ld32(0x863dd0);
    return active>=0x100000 && active<kRamSize-visibility && ld8(active+visibility);
}

namespace detail {
namespace packets = ::at1::hud_source;
// Nine frame pieces, name, then label/number/trough and the type-42
// stripes of each stat. Reserve distinct slots for the live and edge passes.
inline constexpr unsigned hp_bar_first=13, mp_label=17, mp_number=18, mp_trough=19, mp_bar_first=20;
inline constexpr unsigned card_members=24;
inline constexpr unsigned hp_card_mask=(1u<<(hp_bar_first+2))-1;
inline constexpr unsigned mp_card_mask=((1u<<(mp_bar_first+2))-1)&~((1u<<mp_label)-1);
struct BurstFills {
    const Cpu *cpu{};
    std::uint64_t invocation{}, frame{}, epoch{}, parent_return{};
    unsigned sp{}, battle{}, context{}, next{};
    ::at1::ui_coordinates::DisplayMetrics display{};
    unsigned phase{}; // 1 Burst, 2 interlude, 3 cards
    std::array<unsigned,4> card_masks{}, required{};
    unsigned last_key{};
    bool expected_burst{};
    packets::ScenePartyTicket ticket() const {return {invocation,frame,epoch,display};}
};
inline thread_local BurstFills burst_fills;
inline thread_local std::uint64_t burst_sequence;
}

// Exact 1CED54 caller boundary at the two sides of 1CF40C -> 2F5898.
// End here retires the EE authorization only; it does not seal the scene.
inline void begin_burst_fills(const Cpu &c) noexcept {
    using namespace detail;
    burst_fills={};
    if (!packets::enabled.load(std::memory_order_acquire) || burst_sequence==UINT64_MAX) return;
    const auto display=::at1::window_ui::display();
    if (!::at1::ui_coordinates::valid(display) || display.drawable_width*3<=display.drawable_height*4) return;
    const auto sp=c.r[29].w[0], battle=c.r[23].w[0], context=c.r[22].w[0], owner=c.r[30].w[0];
    if (c.r[29].d[0]!=sp || c.r[23].d[0]!=battle || c.r[22].d[0]!=context || c.r[30].d[0]!=owner ||
        !stack(sp,192) || !stack(battle,burst_offset+4) || !stack(owner,4) || !stack(context,104) ||
        ld32(battle)!=owner || ld32(owner)!=context || c.r[16].d[0]!=battle+burst_offset) return;
    const auto frame=packets::source_frame();
    if (!frame) return;
    BurstFills p{&c,++burst_sequence,frame,packets::epoch.load(std::memory_order_acquire),ld64(sp+184),
        sp,battle,context,0,display,1};
    p.expected_burst=burst_visible(battle+burst_offset);
    if (packets::begin_party(p.ticket())) burst_fills=p;
}
namespace detail {
inline bool current(const BurstFills &p,const Cpu &c) noexcept {
    return p.cpu==&c && packets::enabled.load(std::memory_order_acquire) &&
        p.frame==packets::source_frame() && p.epoch==packets::epoch.load(std::memory_order_acquire);
}
inline bool parent(const BurstFills &p,const Cpu &c) noexcept {
    return current(p,c) && c.r[29].d[0]==p.sp && c.r[23].d[0]==p.battle &&
        c.r[22].d[0]==p.context && ld64(p.sp+184)==p.parent_return;
}
inline void screen(BurstFills &p,packets::Family family,std::uint64_t context,
                   screen_source::Draw &draw) noexcept {
    if(p.next>=packets::party_capacity || context!=p.context || draw.count!=2) {p={};return;}
    packets::Vertex v{};
    v.owner=p.sp;v.family=family;v.reserved=p.next++;
    v.frame=p.frame;v.epoch=p.epoch;v.display=p.display;v.scene_invocation=p.invocation;
    const auto position=[](const screen_source::Vertex &v) {
        return std::uint64_t(v.x)|(std::uint64_t(v.y)<<16)|(std::uint64_t(v.z)<<32);
    };
    v.original=v.actual=position(draw.vertices[0]);
    packets::Pair pair{v,v};
    pair.second.original=pair.second.actual=position(draw.vertices[1]);
    draw.hud=pair;
}
inline bool burst_row(const BurstFills &p,unsigned list,unsigned d) noexcept {
    return stack(list,112+192) && p.sp==list+112 && ld64(p.sp+184)==p.parent_return &&
        ld64(list+32)==0x11907c && ld64(list+48)==0x2f5034 && ld64(list+64)==p.battle+burst_offset &&
        ld64(list+80)==0x2f58b8 && ld64(list+96)==0x1cf414 && burst_shape() && !ld32(d+8);
}
}
inline void end_burst_fills(const Cpu &c) noexcept {
    auto &p=detail::burst_fills;
    if (!detail::parent(p,c) || p.phase!=1 || p.next!=(p.expected_burst?5u:0u)) {p={}; return;}
    p.phase=2;
}

// Type 5 -> 115A28. Observe once, after the last XYZ2, on the one
// non-yielding tail that wrote the complete REGLIST. The sprite address
// alone is never authority: the retail descriptor and every list caller
// must lead back to the recorded battle draw invocation.
inline void record_burst_fill(const Cpu &c,screen_source::Draw &draw) noexcept {
    using namespace detail;
    auto &p=burst_fills;
    constexpr unsigned list_depth=2304, parent_depth=list_depth+112;
    if (!current(p,c) || p.phase!=1 || p.next>=2) return;
    const auto sp=c.r[29].w[0];
    if (c.r[29].d[0]!=sp || !stack(sp,parent_depth+192) || p.sp!=sp+parent_depth ||
        ld64(p.sp+184)!=p.parent_return || ld64(sp+64)!=0x116940 || ld64(sp+2296)!=0x1163f4 ||
        c.r[17].d[0]!=p.context) return;
    const auto list=sp+list_depth;
    const auto d=burst_sign-4*48+48*p.next;
    if (ld64(sp+2224)!=d || ld64(sp+40)!=d || !burst_row(p,list,d) || c.r[16].d[0]!=ld32(d)) return;
    screen(p,packets::Family::party_burst_fill,c.r[17].d[0],draw);
}

inline void begin_party_cards(const Cpu &c) noexcept {
    using namespace detail;
    auto &p=burst_fills;
    if (!parent(p,c) || p.phase!=2 || !stack(p.battle,party_offset+456)) {p={}; return;}
    p.phase=3;
    const auto party=p.battle+party_offset;
    if (!(ld64(party+448)&0x10000)) {p={}; return;}
    for (unsigned i=0;i<4;++i) {
        const auto slot=party+64+96*i;
        if (std::int16_t(ld16(slot+56))==-1) continue;
        p.required[i]=hp_card_mask;
        if (std::int32_t(ld32(slot+80))>0) p.required[i]|=mp_card_mask;
    }
    if (std::ranges::none_of(p.required,[](unsigned m){return m!=0;})) p={};
}

inline void end_party_cards(const Cpu &c) noexcept {
    using namespace detail;
    auto &p=burst_fills;
    if (parent(p,c) && p.phase==3) {
        bool complete=true;
        for (unsigned i=0;i<4;++i) complete &= (p.card_masks[i]&p.required[i])==p.required[i];
        if (complete) packets::publish_party(p.ticket(),p.next);
        p={};
    }
}

namespace detail {
inline std::optional<unsigned> card_slot(const BurstFills &p,unsigned list,unsigned d,unsigned type) noexcept {
    if (p.phase!=3 || !owns_list(list,d,type) || p.sp!=list+160 || ld64(p.sp+184)!=p.parent_return ||
        ld64(list+136)!=p.battle || ld64(list+128)!=p.context) return {};
    const auto i=ld64(list+64);
    if (i>=4 || !p.required[i] || ld64(list)!=p.battle+party_offset+64+96*i ||
        (d>=hp_mp_list)!=bool(p.required[i]&mp_card_mask)) return {};
    return unsigned(i);
}
inline bool card_member(const BurstFills &p,unsigned slot,unsigned bit) noexcept {
    if (bit>=card_members) return false;
    const auto flag=1u<<bit;
    return (p.required[slot]&flag) && !(p.card_masks[slot]&flag) &&
        1+slot*card_members+bit>p.last_key;
}
inline void accept_card_member(BurstFills &p,unsigned slot,unsigned bit) noexcept {
    p.card_masks[slot]|=1u<<bit;
    p.last_key=1+slot*card_members+bit;
}
inline unsigned row_index(unsigned d) {return (d-(d>=hp_mp_list?hp_mp_list:hp_list))/48;}
}

inline void record_party_sprite(const Cpu &c,bool stretch,screen_source::Draw &draw) noexcept {
    using namespace detail;
    auto &p=burst_fills;
    if (!current(p,c)) return;
    const auto sp=c.r[29].w[0], sprite=c.r[17].w[0];
    if (c.r[29].d[0]!=sp || !stack(sp,2704)) return;
    const auto d=ld32(sp+40);
    const auto ra=ld64(sp+80);
    if (p.phase==1 && !stretch && ld64(sp+48)==0x114a70 && ra==0x118b90 &&
        (d==burst_sign-96 || d==burst_sign-48) && ld64(sp+2312)==0x1163f4 &&
        burst_row(p,sp+2320,d)) {
        if (p.next!=2+(d-(burst_sign-96))/48 || c.r[17].d[0]!=ld32(d)) {p={};return;}
        screen(p,packets::Family::party_burst_frame,c.r[16].d[0],draw);
        return;
    }
    if (p.phase!=3 || !panel(sp,sprite)) return;
    const bool label=!stretch && ra==0x118b90;
    const auto fr=sp+(stretch?112:96);
    const auto list=(label?sp+96:fr+224)+2224;
    const auto desc=label?d:ld32(fr+184);
    const auto slot=card_slot(p,list,desc,label?0:11);
    if (!slot) return;
    unsigned bit=card_members;
    if (stretch) {
        switch (ld64(sp+96)) {
        case 0x120d88: bit=0;break; case 0x120db8: bit=1;break; case 0x120de8: bit=2;break;
        case 0x120e18: bit=3;break; case 0x120e48: bit=4;break;
        }
    } else if (!label) {
        switch (ra) {case 0x120e94:bit=5;break;case 0x120eb4:bit=6;break;case 0x120ed4:bit=7;break;case 0x120ef4:bit=8;break;}
    } else {
        switch (row_index(d)) {case 1:bit=9;break;case 2:bit=10;break;case 6:bit=12;break;case 8:bit=mp_label;break;case 12:bit=mp_trough;break;}
    }
    if (!card_member(p,*slot,bit)) {p={};return;}
    accept_card_member(p,*slot,bit);
    screen(p,packets::Family::party_card,c.r[16].d[0],draw);
}

inline bool bar(std::uint32_t sp) noexcept;
inline void record_party_bar(const Cpu &c,screen_source::Draw &draw) noexcept {
    using namespace detail;
    auto &p=burst_fills;
    const auto sp=c.r[29].w[0];
    if (!current(p,c) || p.phase!=3 || c.r[29].d[0]!=sp || !bar(sp)) return;
    const auto d=ld32(sp+168);
    const auto slot=card_slot(p,sp+256+2224,d,42);
    if (!slot) return;
    const auto object=sp+256+1984;
    const bool edge=ld64(sp+32)==0x12487c;
    const auto stripe=c.r[20].d[0]; // 124484's loop counter, untouched by 10F6A4
    if (ld16(d+8)!=5 || ld64(sp+24)!=object || c.r[17].d[0]!=sp+48+(edge?48:32) ||
        ld16(object+112)!=2 || stripe>=2 || !ld8(object+144) || ld8(object+145)) {p={};return;}
    const auto first=row_index(d)==7?hp_bar_first:mp_bar_first;
    // 124484 always emits two live stripes in this mode. It emits both
    // edge stripes if its EE float comparison against zero finds a delta.
    const bool has_edge=fp::key(ld32(object+136))!=0;
    const auto edges=3u<<(first+2);
    if (!edge && stripe==0 && !(p.card_masks[*slot]&(1u<<first))) {
        if (has_edge) p.required[*slot]|=edges;
    } else if (has_edge!=bool(p.required[*slot]&edges)) {p={};return;}
    const auto bit=first+(edge?2u:0u)+unsigned(stripe);
    if (!card_member(p,*slot,bit)) {p={};return;}
    accept_card_member(p,*slot,bit);
    screen(p,packets::Family::party_bar,c.r[16].d[0],draw);
}

struct TypedPartyPart {
    detail::packets::ScenePartyTicket ticket{};
    unsigned ordinal{}, slot{}, bit{};
    bool card{};
};
inline TypedPartyPart party_number(const Cpu &c) noexcept {
    using namespace detail;
    const auto &p=burst_fills;
    if (!current(p,c) || c.r[19].d[0]!=p.context) return {};
    const auto sp=c.r[29].w[0], d=c.r[16].w[0];
    if (p.phase==1 && d==burst_sign && p.next==4 && burst_row(p,sp,d)) return {p.ticket(),p.next};
    const auto slot=card_slot(p,sp,d,20);
    if (!slot) return {};
    const auto row=row_index(d), bit=row==3?11u:mp_number;
    if ((row!=3 && row!=9) || !card_member(p,*slot,bit)) return {};
    return {p.ticket(),p.next,*slot,bit,true};
}
inline void accept_party_number(const Cpu &c,const TypedPartyPart &part) noexcept {
    auto &p=detail::burst_fills;
    if (!part.ticket.invocation || !detail::current(p,c) || part.ticket!=p.ticket() || part.ordinal!=p.next) return;
    if (part.card) detail::accept_card_member(p,part.slot,part.bit);
    ++p.next;
}

inline std::optional<::at1::battle_numbers::PartyAnchor> party_anchor(std::uint32_t party) noexcept {
    constexpr unsigned origins=0x890990;
    if (party<0x100000 || !detail::stack(party,456) || !(ld64(party+448)&0x10000)) return {};
    const int x=(std::int32_t(ld32(party+4))>>4)-1728;
    const int y=(std::int32_t(ld32(party+8))>>4)-1824;
    int left=640, right=0, top=448;
    for (unsigned i=0; i<4; ++i) {
        const auto slot=party+64+96*i;
        if (ld16(slot+56)==0xffff) continue;
        const bool has_mp=std::int32_t(ld32(slot+80))>0;
        const auto card=has_mp ? detail::hp_mp_list : detail::hp_list;
        const auto width=ld32(card+16);
        if (ld32(card)!=detail::frame_atlas || ld16(card+12)!=11 || width!=124) return {};
        const auto l=std::int64_t(x)+std::int32_t(ld32(origins+8*i));
        auto t=std::int64_t(y)+std::int32_t(ld32(origins+8*i+4));
        if (has_mp) t=std::min<std::int64_t>(t,325);
        if (l<0 || l+width>640 || t<0) return {};
        // A collapsed card does not own screen space. A visible MP card
        // still anchors the readout, independent of the current Burst X/Y.
        if (t>=448) continue;
        left=std::min(left,int(l)); right=std::max(right,int(l+width)); top=std::min(top,int(t));
    }
    if (left>=right) return {};
    return ::at1::battle_numbers::PartyAnchor{left*16,right*16,top*16};
}

// 1CF408 passes battle+DD1D4 to 2F5898. The next callee, 2F4FEC,
// saves that r16 before adding 40 to reach the drawable Burst object.
// This is the same proof for its four gauge sprites and complete percent run.
inline std::optional<std::uint32_t> burst_object(unsigned sp,unsigned d) noexcept {
    constexpr auto delta=burst_offset-party_offset;
    if (d<burst_base || d>burst_sign+48 || (d-burst_base)%48 || !detail::stack(sp,104) ||
        ld64(sp+32)!=0x11907c || ld64(sp+48)!=0x2f5034 || ld64(sp+80)!=0x2f58b8 ||
        ld64(sp+96)!=0x1cf414 || !burst_shape()) return {};
    const auto owner=ld64(sp+64);
    if (owner<delta+0x100000 || owner>kRamSize-144) return {};
    return unsigned(owner);
}
inline bool burst_panel_enabled(bool wide_session,float scale) noexcept {
    return (scale==::at1::camera::classic_x_scale ||
            (wide_session && scale>0.f && scale<::at1::camera::classic_x_scale)) &&
        ::at1::hud_source::enabled.load(std::memory_order_acquire);
}
inline std::optional<::at1::battle_numbers::PartyAnchor> burst_panel_party(unsigned sp,unsigned d) noexcept {
    const auto owner=burst_object(sp,d);
    return owner ? party_anchor(*owner-burst_offset+party_offset) : std::nullopt;
}

// The original 2F4FEC wrapper reads origin from the object, before applying
// live descriptor placement and fill height. Translate each of its four
// exact sprites by the same amount, preserving UVs, colors and composition.
inline bool place_burst_gauge(const Cpu &c,unsigned kind,unsigned sprite,screen_source::Draw &draw,bool wide_session) noexcept {
    namespace coords=::at1::ui_coordinates::source;
    namespace numbers=::at1::battle_numbers;
    using Panel=numbers::BurstPanel;
    if ((kind!=0 && kind!=6) || !draw.frame || draw.count!=2 ||
        !draw.textured || !draw.fixed_uv || draw.paint || draw.canvas ||
        draw.texture.image.object!=numbers::texture_descriptor) return false;
    const auto scale=::at1::camera::active_x_scale();
    if (!burst_panel_enabled(wide_session,scale)) return false;
    const auto sp=c.r[29].w[0], depth=kind==6 ? 2304u : 2320u;
    if(c.r[29].d[0]!=sp || !detail::stack(sp,depth+104)) return false;
    const auto d=ld32(sp+40);
    if(kind==6) {
        if(d<burst_base || d>burst_base+48 || ld64(sp+2224)!=d ||
            ld64(sp+64)!=0x116940 || ld64(sp+2296)!=0x1163f4) return false;
    } else {
        if(d<burst_sign-96 || d>burst_sign-48 || ld64(sp+48)!=0x114a70 ||
            ld64(sp+80)!=0x118b90 || ld64(sp+2312)!=0x1163f4) return false;
    }
    const auto owner=burst_object(sp+depth,d);
    if (!owner || ld32(d)!=sprite || ld16(sprite)!=785 ||
        !party_anchor(*owner-burst_offset+party_offset)) return false;
    constexpr int u=coords::gs_units;
    const int x=(coords::gs_origin_x+std::int16_t(ld16(*owner+40+100)))*u;
    const int y=(coords::gs_origin_y+std::int16_t(ld16(*owner+40+102)))*u;
    const auto &a=draw.vertices[0],&b=draw.vertices[1];
    if(int(a.x)<x || int(a.y)<y || a.x>=b.x || a.y>=b.y ||
        int(b.x)>x+Panel::gauge_width*u || int(b.y)>y+Panel::gauge_height*u) return false;
    int dx{},dy{};
    if (scale==::at1::camera::classic_x_scale) {
        const int suffix=std::int16_t(ld16(burst_sign+4))+int(numbers::glyph(numbers::Kind::burst,'%').width);
        const int right=x-coords::gs_origin_x*u+suffix*u;
        if (right>numbers::burst_canvas_limit*u || suffix<Panel::gauge_width) return false;
        dx=numbers::classic_burst_dx(right);
        if (!dx) return false;
    } else {
        dx=(coords::gs_origin_x+Panel::gauge_left(scale))*u-x;
        dy=(coords::gs_origin_y+Panel::top)*u-y;
    }
    for(auto &v:std::span(draw.vertices).first(2)) {
        v.x=unsigned(int(v.x)+dx);
        v.y=unsigned(int(v.y)+dy);
    }
    return true;
}

inline bool bar(std::uint32_t sp) noexcept {
    // Type 42 -> 124430(32) -> 124484(176) -> 10f6a4(48). Both
    // live and damage/empty edges use these two packet endpoint stores.
    using namespace detail;
    return stack(sp,256+2376) && (ld64(sp+32)==0x1246d8 || ld64(sp+32)==0x12487c) &&
           ld64(sp+200)==0x124458 && ld64(sp+240)==0x118f84 &&
           owns(sp+256,ld32(sp+168),42);
}
} // namespace ps2::at1_battle_hud
