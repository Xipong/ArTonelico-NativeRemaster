#pragma once

#include "at1_battle_glyphs.hpp"
#include "at1_battle_hud.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_hud_source.hpp"
#include "at1_widescreen.hpp"
#include "at1_texture_manager.hpp"
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include <cstring>

// Retail 1163B0 list owner, before 116588 allocates its formatter frame. This
// adapter replaces complete HP/MP and Burst groups, never arbitrary font users.
namespace ps2::at1_battle_numbers_source {
namespace numbers = ::at1::battle_numbers;
namespace detail {
inline constexpr std::uint32_t texture = 0xadeae0+785*320;
inline constexpr std::uint32_t font = 0x40c030, alphabet = 0x40bee0;
inline constexpr std::uint32_t rgba = 0xa7a778, fade = 0xc265dc;

constexpr bool ram(std::uint32_t p, unsigned n) noexcept {
    return p>=0x100000 && p<=kRamSize-n;
}
inline int half(std::uint32_t p) noexcept { return std::int16_t(ld16(p)); }
inline bool sprite_source(std::uint32_t p, numbers::Glyph g) noexcept {
    return ld16(p)==785 && half(p+2)==int(g.u) && half(p+4)==int(g.v) &&
        half(p+6)==int(g.u+g.width-1) && half(p+8)==int(g.v+g.height-1) &&
        half(p+10)==int(g.width) && half(p+12)==int(g.height) &&
        !ld16(p+14) && !ld16(p+16) && !ld16(p+18);
}
inline bool font_source(numbers::Kind kind) noexcept {
    if (ld32(0x40c068)!=font || ld32(font+20)!=alphabet ||
        ld32(0x56e288)!=0x3f800000 || ld32(0x56e28c)!=0x3f800000 ||
        ld32(0x9680fc)!=0x3f800000 || ld32(0x968108)!=0x44d80000 ||
        ld32(0x96810c)!=0x44e40000 || ld32(0x9680d8)!=0x00006425 ||
        ld32(0x94b1e4)!=0x44 || ld32(0x968110)!=0x118b58 ||
        ld32(0x968160)!=0x117648 || ld32(0x970350)!=0x11b9e8) return false;
    namespace revision=source_memory_revision;
    static constexpr char expected[]="0123456789+-*/:. ";
    static_assert(revision::covers_data(revision::Proof::battle_stats_font,alphabet,sizeof(expected)) &&
        revision::covers_data(revision::Proof::battle_burst_font,alphabet,sizeof(expected)) &&
        revision::covers_data(revision::Proof::battle_stats_font,0x49da60,220) &&
        revision::covers_data(revision::Proof::battle_burst_font,0x49d6d8,220));
    // One verification per admitted table revision, shared by HP/MP rows.
    // The selectors and live scale/context above are still checked every time.
    static std::array<revision::CachedCheck,2> checks;
    const bool burst=kind==numbers::Kind::burst;
    const auto proof=burst?revision::Proof::battle_burst_font:revision::Proof::battle_stats_font;
    return checks[burst].matches(revision::revision(PS2_RAM,proof),[kind,burst] {
        if (std::memcmp(PS2_RAM+alphabet,expected,sizeof(expected))) return false;
        const auto atlas=burst?0x49d6d8u:0x49da60u;
        for (unsigned i=0;i<10;++i)
            if (!sprite_source(atlas+20*i,numbers::glyph(kind,char('0'+i)))) return false;
        return sprite_source(atlas+200,numbers::glyph(kind,burst?'%':'/'));
    });
}
inline bool descriptor(std::uint32_t d, bool numeric) noexcept {
    if (ld16(d+8) || ld16(d+10) || ld32(d+12)!=(numeric?20u:0u)) return false;
    if (numeric) {
        const auto pattern=ld32(d+24);
        if (pattern && (!ram(pattern,1) || ld8(pattern))) return false;
    }
    return true;
}
inline constexpr unsigned charge_list=0x4a8058;
namespace src = ::at1::ui_coordinates::source;
struct DockedBurst {
    std::uint64_t frame{},epoch{};
    unsigned battle{},caller_sp{};
    src::Rect bounds{};
};
inline thread_local DockedBurst docked_burst;

inline void remember_docked_burst(const Cpu &c,const numbers::Draw &draw) noexcept {
    namespace hud = ps2::at1_battle_hud;
    const auto sp=c.r[29].w[0];
    if (draw.row.kind!=numbers::Kind::burst || !draw.wide || ld64(sp+96)!=0x1cf414 ||
        draw.row.placement.frame!=draw.frame || draw.row.placement.epoch!=draw.epoch) return;
    const auto owner=ld64(sp+64); // saved battle+DD1D4 in 2F4FEC
    if (owner<0x100000+hud::burst_offset || owner>kRamSize-144) return;
    const auto origin=numbers::percent_origin(draw.row);
    if (!origin || ((origin->x|origin->y)&15)) return;
    // Both draw chains have 112 bytes of frames below the same 1CED54 call.
    // Record the acknowledged row, not the party fields that may change at 1CF484.
    docked_burst={draw.frame,draw.epoch,unsigned(owner)-hud::burst_offset,sp+112,
        {origin->x,origin->y,origin->x+int(draw.row.width())*src::gs_units,
         origin->y+int(draw.row.height())*src::gs_units}};
}

// Effect 7 emits two headings first, then a type-7 sign and type-22
// centered decimal string. Only the two-row percentage list is relocated.
inline std::optional<src::Rect> charge_bounds(int x,int y) noexcept {
    constexpr unsigned d=charge_list, sign=0x4a18dc, digits=0x4a1940;
    const auto n=numbers::format(std::int32_t(ld32(d+48+16)));
    if (!n || ld32(d)!=sign || ld32(d+12)!=7 || ld32(d+8) || ld32(d+16)!=100 || ld32(d+20)!=100 ||
        ld32(d+48)!=digits || ld32(d+48+12)!=22 || ld32(d+48+8) || ld32(d+48+20)!=0x640064 ||
        ld32(d+48+24)!=0x94b6e8 || ld8(0x94b6e8) || ld32(d+96) ||
        ld32(0x96812c)!=0x116ae8 || ld32(0x968168)!=0x117a78 || ld32(0x970354)!=0x11ba10 ||
        ld32(0x56e288)!=0x3f800000 || ld32(0x56e28c)!=0x3f800000 || ld32(0x968100)!=0x42c80000 ||
        ld16(sign)!=815 || ld16(sign+10)!=41 || ld16(sign+12)!=36 || ld32(sign+16)) return {};
    for (unsigned i=0; i<10; ++i) {
        const unsigned s=digits+20*i;
        if (ld16(s)!=815 || ld16(s+10)!=30 || ld16(s+12)!=36 || ld32(s+16) ||
            half(s+6)-half(s+2)+1!=30 || half(s+8)-half(s+4)+1!=36) return {};
    }
    constexpr int units=src::gs_units;
    const int sx=x+half(d+4)*units, sy=y+half(d+6)*units;
    const int dx=x+half(d+48+4)*units, dy=y+half(d+48+6)*units;
    const int half_width=int(n->size)*15*units;
    const src::Rect bounds{std::min(sx,dx-half_width),std::min(sy,dy),
                          std::max(sx+41*units,dx+half_width),std::max(sy,dy)+36*units};
    return bounds.left>=0 && bounds.right<=src::width*units && bounds.top>=0 &&
        bounds.bottom<=src::height*units ? std::optional(bounds) : std::nullopt;
}

inline void separate_charge(Cpu &c) noexcept {
    namespace hud = ps2::at1_battle_hud;
    if (!at1_widescreen::session().native_ui_active() || g_watch_on) return;
    const auto sp=c.r[29].w[0], battle=c.r[23].w[0];
    if (c.r[29].d[0]!=sp || c.r[23].d[0]!=battle || !hud::detail::stack(sp,104) ||
        !ram(battle,hud::charge_offset+33) || ld64(sp+32)!=0x11907c || ld64(sp+48)!=0x307a58 ||
        ld64(sp+72)!=0x2f41c4 || ld64(sp+96)!=0x1cf4b4 || ld64(sp+64)!=battle+hud::charge_offset ||
        !hud::burst_shape()) return;
    const auto native=docked_burst;
    docked_burst={}; // same list invocation consumes the earlier receipt at most once
    const auto burst=battle+hud::burst_offset;
    // Same visibility checks as 2F5898 -> 2F4FEC, not the displayed value
    // from a previous frame. The origin is stored in the drawable at +40.
    const auto current=ld32(0x863dd0);
    constexpr unsigned visible=0x1260e0+28199;
    if (!ram(current,visible+1) || !ld8(current+visible) || ld32(burst)==~0u) return;
    constexpr int units=src::gs_units;
    const auto gx=c.r[18].sd[0], gy=c.r[17].sd[0];
    if (gx<src::gs_origin_x*units || gx>(src::gs_origin_x+src::width)*units ||
        gy<src::gs_origin_y*units || gy>(src::gs_origin_y+src::height)*units || gx%units || gy%units) return;
    const auto charge=charge_bounds(int(gx)-src::gs_origin_x*units,int(gy)-src::gs_origin_y*units);
    if (!charge) return;

    constexpr auto sign=hud::burst_sign, digits=sign+48;
    const auto value=numbers::format(std::int32_t(ld32(digits+16)));
    if (!value || !font_source(numbers::Kind::burst) || !descriptor(sign,false) || !descriptor(digits,true)) return;
    const int bx=half(burst+40+100), by=half(burst+40+102);
    numbers::Row row{{*value,(bx+half(digits+4)-int(value->size)*19)*units,(by+half(digits+6))*units,units},
                     {},numbers::Kind::burst};
    if (row.delimiter_x()!=(bx+half(sign+4))*units || row.current.y!=(by+half(sign+6))*units) return;

    // A native row can also have a classic target. Protect its original
    // position and the acknowledged wide position, when present.
    int lane_end=src::width*units;
    bool overlaps=false;
    const auto protect=[&](src::Rect white) {
        const auto [l,t,r,b]=white;
        if (r<=0 || l>=src::width*units || charge->top>=b || charge->bottom<=t) return;
        lane_end=std::min(lane_end,l);
        overlaps |= charge->left < r && charge->right > l;
    };
    protect({row.current.x,row.current.y,row.end_x(),row.current.y+int(row.height())*units});
    if (native.frame && native.battle==battle && native.caller_sp==sp+112 &&
        native.frame==::at1::hud_source::source_frame() &&
        native.epoch==::at1::hud_source::epoch.load(std::memory_order_acquire)) protect(native.bounds);
    if (!overlaps) return;
    constexpr auto end=::at1::ui_coordinates::Edge::end;
    constexpr auto gap=::at1::ui_layout::battle_party.burst_gap16;
    if (const auto offset=src::dock_group(*charge,{0,0,lane_end,src::height*units},src::AxisDock{end,gap})) {
        // 1163B0 owns r18 for the whole list, including ordinary preemption
        // between descriptors. Its return restores the caller's r18.
        c.r[18].sd[0]+=offset->dx16;
    }
}

inline std::optional<std::uint64_t> tint(std::uint32_t d, bool numeric) noexcept {
    auto value=ld64(rgba);
    if (const auto override=ld32(d+28)) {
        const auto opacity=ld32(fade);
        if (opacity>128 || (override>>24)>128) return {};
        value=(override&0xffffffu)|std::uint64_t((override>>24)*opacity/128)<<24;
    }
    if (numeric) {
        const auto packed=std::int32_t(ld32(d+20));
        if (packed>999999999) {
            const auto rgb=unsigned(packed-1000000000);
            const auto r=rgb/1000000,g=rgb/1000%1000,b=rgb%1000;
            if (r>255 || g>255 || b>255 || ld8(fade)>128) return {};
            value=r|(g<<8)|(b<<16)|(unsigned(ld8(fade))<<24);
        } else value=std::uint32_t(value)?std::uint32_t(value):0x80808080u;
        // 119A94 forms RGBAQ with a sign-extending 32-bit alpha shift. Fully
        // opaque source alpha (128) therefore also writes Q=0xffffffff.
        value=std::uint64_t(std::int64_t(std::int32_t(std::uint32_t(value))));
    }
    const auto alpha=(value>>24)&255u;
    return alpha && alpha<=128 ? std::optional(value) : std::nullopt;
}
inline numbers::Sprite sprite(numbers::Glyph g,int x,int y) noexcept {
    const auto uv=[](unsigned u,unsigned v) {return std::uint64_t(u*16+8)|(std::uint64_t(v*16+8)<<16);};
    const auto xyz=[](int x,int y) {return std::uint64_t(unsigned(x+1728*16))|
        (std::uint64_t(unsigned(y+1824*16))<<16);};
    return {uv(g.u,g.v),xyz(x,y),uv(g.u+g.width,g.v+g.height),xyz(x+int(g.width*16),y+int(g.height*16))};
}
struct Plan {
    numbers::Draw draw;
    unsigned descriptors{}, atlas{};
};

inline std::optional<Plan> prepare(const Cpu &c) {
    const auto sp=c.r[29].w[0], d=c.r[16].w[0], context=c.r[19].w[0];
    if (g_watch_on || c.budget<0 || c.r[28].d[0]!=0xa7ea70 || c.r[29].d[0]!=sp ||
        c.r[16].d[0]!=d || c.r[19].d[0]!=context || !ram(context,104) || (context&15) ||
        std::int32_t(ld32(context+100))<0) return {};
    bool burst=at1_battle_hud::burst_list(sp,d) && d==0x4a2c28+4*48;
    if (!burst) {
        if (!at1_battle_hud::detail::owns_list(sp,d,20)) return {};
        const auto start=d>=at1_battle_hud::detail::hp_mp_list?
            at1_battle_hud::detail::hp_mp_list:at1_battle_hud::detail::hp_list;
        const auto row=(d-start)/48;
        if (row!=3 && row!=9) return {};
    }
    const auto kind=burst?numbers::Kind::burst:numbers::Kind::stats;
    if (!font_source(kind) || ld32(0xa7a798)) return {}; // original sign Z
    // sprintf's first use may run __sinit and initialize persistent libc FILE
    // objects. That is not dead formatter scratch; let its original owner run.
    const auto reent=ld32(0x8fb7f8);
    if (!ram(reent,60) || !ld32(reent+56)) return {};
    const auto x=c.r[18].sd[0], y=c.r[17].sd[0];
    if (x%16 || y%16 || x<1728*16 || y<1824*16 || x>2368*16 || y>2272*16) return {};
    Plan plan;
    auto &draw=plan.draw;
    draw.frame=::at1::hud_source::source_frame();
    draw.epoch=::at1::hud_source::epoch.load(std::memory_order_acquire);
    if (!draw.frame || !draw.epoch) return {};
    draw.wide=at1_widescreen::session().native_ui_active();
    draw.owner=std::atomic_load(&::at1::battle_materials::sources);
    if (!draw.owner || !::at1::battle_glyphs::find_atlas(*draw.owner)) return {};
    draw.asset=unsigned(draw.owner->assets.size());
    for (unsigned i=0;i<draw.owner->assets.size();++i)
        if (::at1::battle_materials::owns(::at1::battle_materials::stats,draw.owner->assets[i])) draw.asset=i;
    if (draw.asset==draw.owner->assets.size()) return {};

    // The list's exact sprite descriptors select texture-manager record 785.
    // Its named image and versioned palette must already be published. A
    // replacement or palette animation passes through its native image owner.
    constexpr auto name=::at1::battle_materials::sheets[0].path;
    if (std::memcmp(PS2_RAM+texture+40,name.data(),name.size()) || ld8(texture+40+name.size()) ||
        !at1_texture_manager::image_ready(texture) || ld16(texture+16)>1 ||
        (ld16(texture+16) && (!at1_texture_manager::palette_ready(texture) || ld16(texture+304)!=ld16(texture+306)))) return {};
    const auto tex0=ld64(texture+32)&scene_source::material_texture_fields;
    const auto psm=unsigned(tex0>>20)&63u;
    if ((psm!=0x13 && psm!=0x1b) || ((tex0>>26)&15)!=8 || ((tex0>>30)&15)!=7 ||
        ((tex0>>34)&7)!=1 || ((tex0>>51)&1023)) return {};
    plan.descriptors=burst?2:3;
    plan.atlas=burst?0x49d6d8:0x49da60;
    const auto field=[&](std::uint32_t at) -> std::optional<numbers::Field> {
        if (!descriptor(at,true)) return {};
        const auto n=numbers::format(std::int32_t(ld32(at+16)));
        if (!n) return {};
        const auto width=burst?19:9;
        return numbers::Field{*n,int(x)-1728*16+(half(at+4)-int(n->size)*width)*16,
            int(y)-1824*16+half(at+6)*16,16};
    };
    const auto current=field(d+(burst?48:0));
    if (!current) return {};
    std::optional<numbers::Row> row;
    if (burst) row=numbers::percentage(*current);
    else {
        const auto maximum=field(d+96);
        if (!maximum) return {};
        row=numbers::pair(*current,*maximum);
    }
    if (!row) return {};
    const auto sign=d+(burst?0:48);
    if (!descriptor(sign,false) || int(x)-1728*16+half(sign+4)*16!=row->delimiter_x() ||
        int(y)-1824*16+half(sign+6)*16!=row->current.y) return {};
    if (burst && draw.wide && ::at1::hud_source::enabled.load(std::memory_order_acquire))
        if (const auto party=at1_battle_hud::burst_list_party_anchor(sp))
            row->placement={*party,draw.frame,draw.epoch};
    draw.texture={tex0,at1_texture_manager::image_source(texture),at1_texture_manager::palette_source(texture,tex0)};
    draw.row=*row;
    draw.run_count=plan.descriptors;
    unsigned common_rgba=0;
    for (unsigned i=0;i<draw.run_count;++i) {
        auto &run=draw.runs[i];
        run.numeric=burst?i==1:i!=1;
        const auto color=tint(d+48*i,run.numeric);
        if (!color || (i && std::uint32_t(*color)!=common_rgba)) return {};
        common_rgba=std::uint32_t(*color); run.rgbaq=*color; run.tex0=tex0;
        if (run.numeric) {
            const auto &f=!burst && i==2?row->maximum:row->current;
            run.count=f.number.size;
            for (unsigned j=0;j<run.count;++j)
                run.sprites[j]=sprite(numbers::glyph(kind,f.number.chars[j]),f.x+int(j*(burst?19:9))*16,f.y);
        } else {
            run.count=1;
            run.sprites[0]=sprite(numbers::glyph(kind,burst?'%':'/'),row->delimiter_x(),row->current.y);
        }
    }
    return plan;
}

inline void commit(const Plan &p) noexcept {
    // Final type20's font selection/scale/color and ALPHA helper mirrors.
    // The font alphabet has no A/a, so 112AFC leaves its lookup fields intact.
    const auto color=std::uint32_t(p.draw.runs[p.draw.run_count-1].rgbaq);
    st32(font,p.atlas); st32(font+28,p.draw.row.kind==numbers::Kind::burst?19:9);
    st32(font+32,p.draw.row.kind==numbers::Kind::burst?22:13); st32(font+36,0);
    st32(0xa76d50,2); st32(0xa76d54,0x3f800000); st32(0xa76d58,0x3f800000);
    st32(0xa7a760,0); st32(0xa7a764,color&255); st32(0xa7a768,(color>>8)&255);
    st32(0xa7a76c,0); st32(0xa7a770,0); st32(0xa7a774,(color>>16)&255);
    st32(0xc2654c,1); st32(0xc26550,0);
}
} // namespace detail

// Zero leaves a foreign descriptor group. Two or three completes the owned
// native group in its ordered list slot.
inline unsigned draw_list(Cpu &c) {
    if (c.r[16].d[0]==detail::charge_list) {
        detail::separate_charge(c);
        return 0; // both original widgets still run in their original order
    }
    if (c.r[16].d[0]==at1_battle_hud::burst_sign) detail::docked_burst={};
    auto plan=detail::prepare(c);
    if (!plan) return 0;
    const auto submit=numbers::submitter.load(std::memory_order_acquire);
    if (!submit) throw std::runtime_error("owned native battle numbers renderer is unavailable");
    const auto party=at1_battle_hud::party_number(c);
    plan->draw.party=party.ticket;
    plan->draw.party_ordinal=party.ordinal;
    if (!submit(plan->draw)) throw std::runtime_error("owned native battle numbers submission refused");
    at1_battle_hud::accept_party_number(c,party);
    detail::remember_docked_burst(c,plan->draw);
    detail::commit(*plan);
    return plan->descriptors;
}
} // namespace ps2::at1_battle_numbers_source
