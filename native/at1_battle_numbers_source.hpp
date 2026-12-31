#pragma once

#include "at1_battle_materials.hpp"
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
inline constexpr std::uint32_t texture = numbers::texture_descriptor;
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
    return checks[burst].matches(revision::revision(ram_identity(),proof),[kind,burst] {
        if (std::memcmp(ram_access_range(alphabet,sizeof expected),expected,sizeof expected)) return false;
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
// The three effect lists have fixed authored callers and share the same
// visual stack. Each list applies its placement to all of its descriptors.
struct ChargeListRow { unsigned list, sprite, caller, width, height, classic_top, classic_bottom, wide_top; };
inline constexpr std::array charge_stack{
    ChargeListRow{0x4a7f98,0x4a18b4,0x307a28,254,54,8,27,7},
    ChargeListRow{0x4a7ff8,0x4a18c8,0x307a40,255,45,30,49,36},
    ChargeListRow{charge_list,0x4a18dc,0x307a58,41,36,52,74,60},
};
// Use one optical scale on both authored axes: the scene's existing X
// projection already keeps a source pixel's display aspect correct.
// The last notice ends before the retail attack plate starts at y80.
inline constexpr double charge_wide_scale=.52, charge_wide_right=632.0;
inline constexpr int charge_wide_max_width=255*120/100; // retail opening boost pulse
static_assert(charge_stack[0].wide_top+charge_stack[0].height*charge_wide_scale<charge_stack[1].wide_top &&
              charge_stack[1].wide_top+charge_stack[1].height*charge_wide_scale<charge_stack[2].wide_top &&
              charge_stack[2].wide_top+charge_stack[2].height*charge_wide_scale<80);
struct ChargePlacement {
    const Cpu *cpu{};
    unsigned stack{};
    const ChargeListRow *row{};
    src::Rect source{};
    std::uint64_t epoch{};
};
inline thread_local ChargePlacement charge_placement;

inline std::optional<src::Rect> charge_bounds(int x,int y) noexcept {
    constexpr unsigned d=charge_list, sign=0x4a18dc, digits=0x4a1940;
    const auto n=numbers::format(std::int32_t(ld32(d+48+16)));
    if (!n || ld32(d)!=sign || ld32(d+12)!=7 || ld32(d+8) || ld32(d+16)!=100 || ld32(d+20)!=100 ||
        ld32(d+48)!=digits || ld32(d+48+12)!=22 || ld32(d+48+8) || ld32(d+48+20)!=0x640064 ||
        ld32(d+48+24)!=0x94b6e8 || ld8(0x94b6e8) || ld32(d+96) ||
        ld32(0x96812c)!=0x116ae8 || ld32(0x968168)!=0x117a78 || ld32(0x970350)!=0x11b9e8 ||
        ld32(0x56e288)!=0x3f800000 || ld32(0x56e28c)!=0x3f800000 || ld32(0x968100)!=0x42c80000 ||
        ld16(sign)!=815 || ld16(sign+10)!=41 || ld16(sign+12)!=36 || ld32(sign+16)) return {};
    for (unsigned i=0; i<10; ++i) {
        const unsigned s=digits+20*i;
        if (ld16(s)!=815 || ld16(s+10)!=30 || ld16(s+12)!=36 || ld32(s+16) ||
            half(s+6)-half(s+2)+1!=30 || half(s+8)-half(s+4)+1!=36) return {};
    }
    constexpr int units=src::gs_units;
    // Retail type 7 adds floor(unscaled width/2) in whole pixels,
    // then subtracts the scaled half in GS units. Its odd 41 px sign
    // starts half a pixel before the descriptor origin at 100%.
    const int source_rounding=::at1::camera::active_x_scale()<::at1::camera::classic_x_scale ? units/2 : 0;
    const int sx=x+half(d+4)*units-source_rounding, sy=y+half(d+6)*units;
    const int dx=x+half(d+48+4)*units, dy=y+half(d+48+6)*units;
    // Type 22 uses the right-aligned 11A870 number formatter. Its measured
    // run width is subtracted from the descriptor anchor before writing XYZ.
    const int width=int(n->size)*30*units;
    const src::Rect bounds{std::min(sx,dx-width),std::min(sy,dy),
                          std::max(sx+41*units,dx),std::max(sy,dy)+36*units};
    return bounds.top>=0 && bounds.bottom<=src::height*units ? std::optional(bounds) : std::nullopt;
}

inline void place_charge_stack(Cpu &c,const ChargeListRow &row) noexcept {
    namespace hud = ps2::at1_battle_hud;
    charge_placement={};
    if (!::at1::hud_source::source_frame()) return;
    const auto sp=c.r[29].w[0], battle=c.r[23].w[0];
    if (c.r[29].d[0]!=sp || c.r[23].d[0]!=battle || !hud::detail::stack(sp,104) ||
        !ram(battle,hud::charge_offset+33) || ld64(sp+32)!=0x11907c || ld64(sp+48)!=row.caller ||
        ld64(sp+72)!=0x2f41c4 || ld64(sp+96)!=0x1cf4b4 || ld64(sp+64)!=battle+hud::charge_offset ||
        ld32(row.list)!=row.sprite || ld32(row.list+8) || ld32(row.list+12)!=7 ||
        ld16(row.sprite+10)!=row.width || ld16(row.sprite+12)!=row.height) return;
    src::Rect source{};
    if(row.list==charge_list) {
        constexpr int u=src::gs_units;
        const auto gx=c.r[18].sd[0], gy=c.r[17].sd[0];
        if (gx<src::gs_origin_x*u || gx>(src::gs_origin_x+src::width)*u ||
            gy<src::gs_origin_y*u || gy>(src::gs_origin_y+src::height)*u || gx%u || gy%u) return;
        const auto bounds=charge_bounds(int(gx)-src::gs_origin_x*u,int(gy)-src::gs_origin_y*u);
        if(!bounds) return;
        source=*bounds;
    }
    charge_placement={&c,sp,&row,source,::at1::hud_source::epoch.load(std::memory_order_acquire)};
}

inline const ChargePlacement *charge_list_owner(const Cpu &c,unsigned frame) noexcept {
    const auto &placement=charge_placement;
    const auto sp=c.r[29].w[0];
    if (placement.cpu!=&c || c.r[29].d[0]!=sp || sp!=placement.stack-frame ||
        placement.epoch!=::at1::hud_source::epoch.load(std::memory_order_acquire) ||
        ld64(placement.stack+32)!=0x11907c || ld64(placement.stack+48)!=placement.row->caller)
        return nullptr;
    return &placement;
}

inline void paint_charge_placement(const ChargePlacement &placement,screen_source::Draw &draw) noexcept {
    constexpr int u=src::gs_units;
    const auto &row=*placement.row;
    auto source=placement.source;
    if(row.list!=charge_list) {
        // The effect applies a live type-7 scale and shifts the rectangle
        // around its authored center. Boost starts at 120% horizontal scale.
        // Match the completed rectangle so that those operands cannot detach it.
        const auto &a=draw.vertices[0], &b=draw.vertices[1];
        source={int(a.x)-src::gs_origin_x*u,int(a.y)-src::gs_origin_y*u,
                int(b.x)-src::gs_origin_x*u,int(b.y)-src::gs_origin_y*u};
        if(source.left>=source.right || source.top>=source.bottom)return;
    }
    const auto x_scale=::at1::camera::active_x_scale();
    if (!(x_scale>0.f && x_scale<=::at1::camera::classic_x_scale)) return;
    const bool wide=x_scale<::at1::camera::classic_x_scale;
    double center{},width{},top{},height{};
    if (wide) {
        const auto display_width=charge_wide_max_width*charge_wide_scale*x_scale;
        const auto display_center=charge_wide_right-display_width*.5;
        const auto authored_right=src::original_x(charge_wide_right,src::Anchor::center,x_scale);
        if ((src::gs_origin_x+authored_right)*u>65535) return;
        center=src::original_x(display_center,src::Anchor::center,x_scale);
        // Preserve the live opening scale up to the original 120% pulse,
        // but reserve its maximum footprint even for smaller notices.
        const auto authored_width=std::min(source.right-source.left,charge_wide_max_width*u);
        width=authored_width*charge_wide_scale;
        const auto slot_height=row.height*charge_wide_scale;
        height=std::min(slot_height,(source.bottom-source.top)*charge_wide_scale/u);
        top=row.wide_top+(slot_height-height)*.5;
    } else {
        // Keep the existing classic HUD exact. Only wide display had the
        // flattened banners combined with the newly responsive X layout.
        const auto right=src::original_x(632.0);
        const auto available=std::min(255.0,right-438.0);
        center=right-available*.5;
        const auto scale=available/255.0;
        width=row.list==charge_list ? (source.right-source.left)*std::min(scale,.68) : row.width*u*scale;
        top=row.classic_top;
        height=row.classic_bottom-row.classic_top;
    }
    const auto map=[&](auto &x,auto &y) {
        const auto tx=(std::int64_t(x)-(src::gs_origin_x*u+source.left))/double(source.right-source.left);
        const auto ty=(std::int64_t(y)-(src::gs_origin_y*u+source.top))/double(source.bottom-source.top);
        x=unsigned(src::floor_fixed((src::gs_origin_x+center)*u+(tx-.5)*width));
        y=unsigned(src::floor_fixed((src::gs_origin_y+top+ty*height)*u));
    };
    map(draw.vertices[0].x,draw.vertices[0].y);
    map(draw.vertices[1].x,draw.vertices[1].y);
    if(draw.paint && draw.paint->bounds) {
        auto &bounds=*draw.paint->bounds;
        map(bounds[0],bounds[1]);
        map(bounds[2],bounds[3]);
    }
}

inline std::optional<std::uint32_t> tint(std::uint32_t d, bool numeric) noexcept {
    auto value=ld32(rgba);
    if (const auto override=ld32(d+28)) {
        const auto opacity=ld32(fade);
        if (opacity>128 || (override>>24)>128) return {};
        value=(override&0xffffffu)|((override>>24)*opacity/128)<<24;
    }
    if (numeric) {
        const auto packed=std::int32_t(ld32(d+20));
        if (packed>999999999) {
            const auto rgb=unsigned(packed-1000000000);
            const auto r=rgb/1000000,g=rgb/1000%1000,b=rgb%1000;
            if (r>255 || g>255 || b>255 || ld8(fade)>128) return {};
            value=r|(g<<8)|(b<<16)|(unsigned(ld8(fade))<<24);
        } else if (!value) value=0x80808080u;
    }
    const auto alpha=(value>>24)&255u;
    return alpha && alpha<=128 ? std::optional(value) : std::nullopt;
}
struct Plan {
    numbers::Draw draw;
    unsigned descriptors{}, atlas{};
    at1_battle_hud::TypedPartyPart party;
};

inline std::optional<Plan> prepare(const Cpu &c) {
    const auto sp=c.r[29].w[0], d=c.r[16].w[0], context=c.r[19].w[0];
    if (c.budget<0 || c.r[28].d[0]!=0xa7ea70 || c.r[29].d[0]!=sp ||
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
    const int limit=burst ? numbers::burst_canvas_limit : src::width;
    if (x%16 || y%16 || x<1728*16 || y<1824*16 || x>(src::gs_origin_x+limit)*16 || y>2272*16) return {};
    Plan plan;
    auto &draw=plan.draw;
    draw.source_owner=d;
    draw.frame=::at1::hud_source::source_frame();
    draw.epoch=::at1::hud_source::epoch.load(std::memory_order_acquire);
    if (!draw.frame || !draw.epoch) return {};
    // The native UI stays bound when a resize restores the 4:3 aperture.
    // Keep the submitted row's spacing tied to its source frame.
    const auto x_scale=::at1::camera::active_x_scale();
    draw.wide=at1_widescreen::session().native_ui_active() &&
              x_scale>0.f && x_scale<::at1::camera::classic_x_scale;
    // The list's exact sprite descriptors select texture-manager record 785.
    // Its named image and versioned palette must already be published. A
    // replacement or palette animation passes through its native image owner.
    constexpr auto name=::at1::battle_materials::sheets[0].path;
    if (std::memcmp(ram_access_range(texture+40,name.size()),name.data(),name.size()) || ld8(texture+40+name.size()) ||
        ld16(texture+16)!=1 || ld16(texture+304)!=ld16(texture+306)) return {};
    const auto tex0=ld64(texture+32)&scene_source::material_texture_fields;
    const auto psm=unsigned(tex0>>20)&63u;
    if (!gs::is_eight(psm) || ((tex0>>26)&15)!=8 || ((tex0>>30)&15)!=7 ||
        ((tex0>>34)&7)!=1 || ((tex0>>51)&1023)) return {};
    const auto image=at1_texture_manager::image_source(texture);
    const auto palette=at1_texture_manager::palette_source(texture,tex0);
    draw.texture={tex0,image,palette};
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
    plan.party=at1_battle_hud::party_number(c);
    std::optional<numbers::Row> row;
    if (burst) {
        const bool overhang=numbers::Row{*current,{},kind}.end_x()>16*src::width;
        if (x>(src::gs_origin_x+src::width)*16 && !overhang) return {};
        numbers::PercentAnchor placement{};
        if ((draw.wide || overhang) && at1_battle_hud::burst_panel_enabled(draw.wide,x_scale))
            if (const auto party=at1_battle_hud::burst_panel_party(sp,d))
                placement={*party,draw.frame,draw.epoch,x_scale};
        row=numbers::percentage(*current,placement);
    } else {
        const auto maximum=field(d+96);
        if (!maximum) return {};
        row=numbers::pair(*current,*maximum);
    }
    if (!row) return {};
    const auto sign=d+(burst?0:48);
    if (!descriptor(sign,false) || int(x)-1728*16+half(sign+4)*16!=row->delimiter_x() ||
        int(y)-1824*16+half(sign+6)*16!=row->current.y) return {};
    draw.row=*row;
    for (unsigned i=0;i<plan.descriptors;++i) {
        const auto color=tint(d+48*i,burst ? i==1 : i!=1);
        if (!color || (i && draw.tint!=*color)) return {};
        draw.tint=*color;
    }
    using Overlap=at1_tim2_transfer::BattleAtlasOverlap;
    const auto overlap=numbers::has_glyph_overlap(draw.row) ? Overlap::require_outline : Overlap::none;
    if (!at1_tim2_transfer::battle_atlas_ready(image,palette.image,overlap)) return {};
    return plan;
}

inline void commit(const Plan &p) noexcept {
    // Final type20's font selection/scale/color and ALPHA helper mirrors.
    // The font alphabet has no A/a, so 112AFC leaves its lookup fields intact.
    const auto color=p.draw.tint;
    st32(font,p.atlas); st32(font+28,p.draw.row.kind==numbers::Kind::burst?19:9);
    st32(font+32,p.draw.row.kind==numbers::Kind::burst?22:13); st32(font+36,0);
    st32(0xa76d50,2); st32(0xa76d54,0x3f800000); st32(0xa76d58,0x3f800000);
    st32(0xa7a760,0); st32(0xa7a764,color&255); st32(0xa7a768,(color>>8)&255);
    st32(0xa7a76c,0); st32(0xa7a770,0); st32(0xa7a774,(color>>16)&255);
    st32(0xc2654c,1); st32(0xc26550,0);
}
} // namespace detail

inline void reset_charge_placement() noexcept { detail::charge_placement={}; }

inline const detail::ChargePlacement *charge_caption_owner(const Cpu &c,unsigned sprite) noexcept {
    constexpr unsigned list_frame=2336;
    const auto *owner=detail::charge_list_owner(c,list_frame);
    const auto sp=c.r[29].w[0];
    return owner && owner->row->sprite==sprite && ld64(sp+40)==owner->row->list &&
        ld64(sp+2328)==0x1163f4 ? owner : nullptr;
}

inline void place_charge_digit(const Cpu &c,screen_source::Draw &draw) noexcept {
    constexpr unsigned list_frame=6576;
    const auto *owner=detail::charge_list_owner(c,list_frame);
    if(owner && owner->row->list==detail::charge_list)detail::paint_charge_placement(*owner,draw);
}

// Zero leaves a foreign descriptor group. Two or three completes the owned
// native group in its ordered list slot.
inline unsigned draw_list(Cpu &c) {
    if (const auto list=c.r[16].d[0]; list>=detail::charge_stack.front().list && list<=detail::charge_list)
        for(const auto &row:detail::charge_stack)
            if(list==row.list) {
                detail::place_charge_stack(c,row);
                return 0;
            }
    auto plan=detail::prepare(c);
    if (!plan) return 0;
    const auto submit=numbers::submitter.load(std::memory_order_acquire);
    if (!submit) throw std::runtime_error("owned native battle numbers renderer is unavailable");
    plan->draw.party=plan->party.ticket;
    plan->draw.party_ordinal=plan->party.ordinal;
    if (!submit(plan->draw)) throw std::runtime_error("owned native battle numbers submission refused");
    at1_battle_hud::accept_party_number(c,plan->party);
    detail::commit(*plan);
    return plan->descriptors;
}
} // namespace ps2::at1_battle_numbers_source
