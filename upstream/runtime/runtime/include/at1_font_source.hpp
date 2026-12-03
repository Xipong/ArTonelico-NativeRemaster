#pragma once

#include "at1_battle_hud.hpp"
#include "at1_battle_numbers_source.hpp"
#include "at1_display_source.hpp"
#include "at1_glyph_cache.hpp"
#include "at1_screen_source.hpp"
#include "at1_texture_manager.hpp"
#include "at1_texture_labels.hpp"
#include "at1_widescreen.hpp"
#include "ps2/cpu.hpp"
#include "ps2/fpu.hpp"
#include "ps2/memory.hpp"
#include "source_memory_revision.hpp"
#include <stdexcept>

namespace ps2::at1_font_source {
namespace detail {
enum class Author : unsigned { number, rectangle, bar };
struct Source {unsigned address,bytes,hash;source_memory_revision::Proof proof;};
inline constexpr Source sources[]{
    {0x119a94,0x798,0x75c7958c,source_memory_revision::Proof::font_numbers},
    {0x13288c,0x168,0x75ba3609,source_memory_revision::Proof::font_rectangle},
    {0x10f6a4,0x13c,0xe332bbbd,source_memory_revision::Proof::ui_bar},
};
static_assert([] {
    for (const auto &source:sources) {
        if(!source_memory_revision::covers_code(source.proof,source.address,source.bytes))return false;
    }
    return true;
}());
inline void require(bool valid,const char *why) {if(!valid)throw std::runtime_error(why);}
inline bool span(unsigned address,unsigned size) {return address>=0x100000 && size<=kRamSize && address<=kRamSize-size;}
inline void authenticate(Author author) {
    const auto index=unsigned(author);
    const auto source=sources[index];
    static std::array<source_memory_revision::CachedCheck,std::size(sources)> checks;
    require(checks[index].matches(source_memory_revision::revision(PS2_RAM,source.proof),[=] {
        unsigned hash=2166136261u;
        for(unsigned i=0;i<source.bytes;++i)hash=(hash^PS2_RAM[source.address+i])*16777619u;
        bool conversion=true;
        if(author==Author::number) {
            for(const auto &[first,bytes,expected]:std::array<std::array<unsigned,3>,2>{{
                {0x3d25e8,0x98,0xa0f47ca0},{0x3d4950,0x58,0x5c4b244a}}}) {
                unsigned actual=2166136261u;
                for(unsigned i=0;i<bytes;++i)actual=(actual^PS2_RAM[first+i])*16777619u;
                conversion&=actual==expected;
            }
        }
        return hash==source.hash && conversion && (author!=Author::rectangle ||
            (ld64(0x58def0)==0x3003400000008001ull && ld64(0x58def8)==0xfffffffffffff551ull)) &&
            (author!=Author::bar || (ld64(0x94b430)==0x4400000000008001ull && ld64(0x94b438)==0x5510));
    }),"Native font source changed");
}
inline std::uint32_t divided(std::uint32_t value,unsigned divisor) {
    return std::uint32_t(std::int32_t(value)/int(divisor));
}
inline std::uint64_t position(const screen_source::Vertex &v) {
    return std::uint64_t(v.x)|(std::uint64_t(v.y)<<16)|(std::uint64_t(v.z)<<32);
}
inline screen_source::Vertex vertex(unsigned x,unsigned y,unsigned z,unsigned rgba,unsigned u=0,unsigned v=0) {
    return {x&65535u,y&65535u,z,rgba,u&16383u,v&16383u};
}
inline ::at1::hud_source::TextureSource texture(unsigned index) {
    constexpr auto first=at1_texture_manager::descriptors,stride=at1_texture_manager::stride;
    require(index<=(kRamSize-first-stride)/stride,"Native font descriptor exceeds RAM");
    const auto address=first+index*stride;
    const auto tex0=ld64(address+32);
    if(index==2 || index==3)return {tex0,{}, {},at1_display_source::texture_descriptor(index).value};
    return {tex0,at1_texture_manager::image_source(address),at1_texture_manager::palette_source(address,tex0)};
}
inline void material(screen_source::Draw &draw,unsigned primitive,std::uint64_t color) {
    using Values=scene_source::WorldMaterialValues;
    draw.material.fields=Values::primitive|Values::color;
    draw.material.primitive_value=primitive;
    draw.material.color_value=color;
    if(draw.textured) {
        const auto &last=draw.vertices[draw.count-1];
        draw.material.fields|=Values::uv;
        draw.material.uv_value=last.u|(std::uint64_t(last.v)<<16);
    }
}
inline void submit(Cpu &c,screen_source::Draw &draw) {
    draw.frame=::at1::hud_source::source_frame();
    const auto consume=screen_source::submit.load(std::memory_order_acquire);
    require(consume && consume(c,draw),"Native font draw publication failed");
}
// Retail 3D25E8 converts the positive EE float product to an unsigned
// integer by truncation, saturating at UINT32_MAX. Decode the bits rather
// than using an implementation-defined out-of-range C++ float conversion.
inline unsigned unsigned_float(unsigned bits) {
    if(bits&0x80000000u)return 0;
    const auto exponent=(bits>>23)&255u;
    if(exponent<127)return 0;
    if(exponent>=159)return ~0u;
    const auto mantissa=(bits&0x7fffffu)|0x800000u;
    const auto shift=exponent-127;
    return shift<23 ? mantissa>>(23-shift) : mantissa<<(shift-23);
}
inline unsigned scaled(Cpu &c,int value,unsigned scale) {
    const auto integer=fp::cvt_s_w(std::uint32_t(value)*16u);
    return unsigned_float(fp::ee::mul(c.fcr31,integer,scale));
}
}

// The original text interpreter and glyph-cache owner have already produced
// these 16-byte glyph records. Keep their source arithmetic, including its
// two different vertical rounding steps, and publish each rectangle in order.
inline void glyphs(Cpu &c) {
    using namespace detail;
    at1_glyph_cache::require_source(at1_glyph_cache::Author::text);
    const auto text=c.r[16].w[0],font=c.r[17].w[0];
    require(span(text,2100) && span(font,178),"Native glyph context exceeds RAM");
    const auto count=ld32(text+2096);
    require(count<=127,"Native glyph run exceeds its source records");
    const auto image=texture(0);
    const auto rgba=ld32(text)|(ld32(text+4)<<8)|(ld32(text+8)<<16)|(ld32(text+12)<<24);
    const auto width=divided(unsigned(ld16(font+22))*ld16(text+60)*ld16(font+174),10000);
    const auto height=divided(unsigned(ld16(font+24))*ld16(text+62)*ld16(font+176),10000);
    const auto z=ld32(0xa7a798);
    for(unsigned i=0;i<count;++i) {
        const auto record=text+64+16*i;
        const auto x=ld32(record);
        auto y=ld32(record+4);
        if(ld16(font+48)) {
            const auto line=unsigned(ld8(record+12));
            require(span(font+130+2*line,2),"Native glyph line exceeds RAM");
            const auto baseline=divided(unsigned(ld16(font+24))*ld16(text+62),100);
            y+=divided((unsigned(ld16(font+130+2*line))-baseline)*ld16(font+176),100);
        }
        const auto slot=std::int32_t(ld32(record+8));
        const auto u=std::uint32_t(slot%21)*384u,v=std::uint32_t(slot/21)*384u;
        screen_source::Draw draw;
        draw.textured=true;draw.blend=true;draw.count=2;draw.texture=image;
        draw.vertices[0]=vertex(x,y,z,rgba,u+8,v+24);
        draw.vertices[1]=vertex(x+width,y+height,z,rgba,u+392,v+408);
        (void)at1_widescreen::session().text_xyz(position(draw.vertices[0]));
        (void)at1_widescreen::session().text_xyz(position(draw.vertices[1]));
        material(draw,0x156,rgba);submit(c,draw);
    }
    c.budget-=int(count*115);
}

// 119A94 retains layout, glyph selection, image/palette publication and the
// Hymmnos image-boundary split. The completed records supply the native
// rectangles directly; there is no display queue allocation or packet tail.
inline void numbers(Cpu &c) {
    using namespace detail;
    authenticate(Author::number);
    const auto sp=c.r[29].w[0],first=c.r[23].w[0],count=c.r[21].w[0];
    require(span(sp,4224) && first<=256 && count<=256-first,"Native number run exceeds its source records");
    if(!count)return;
    const auto first_record=ld32(sp+16*first);
    require(span(first_record,20),"Native number glyph exceeds RAM");
    const auto image_index=ld16(first_record);
    const auto image=texture(image_index);
    const auto charge=at1_texture_labels::charge_glyph;
    // Type 22 tail-enters 118240, which calls 11B958 with right alignment.
    // 11A870 saves the original descriptor before replacing r21 with digits.
    const bool charge_run=image_index==815 && span(sp,6688) &&
        ld64(sp+4216)==0x119a88 && ld64(sp+4224)==0x11a8f4 &&
        ld64(sp+4296)==0x11ba08 && ld32(sp+4280)==0x4a8088 &&
        ld64(sp+4336)==0x118248 && ld64(sp+6568)==0x1163f4 &&
        ld64(sp+6608)==0x11907c && ld64(sp+6624)==0x307a58 &&
        ld64(sp+6648)==0x2f41c4 && ld64(sp+6672)==0x1cf4b4;
    const auto rgba=ld32(0xa7a764)|(ld32(0xa7a768)<<8)|(ld32(0xa7a774)<<16)|
        (unsigned(ld8(sp+16*first+12))<<24);
    const auto scale_x=ld32(0xa76d54),scale_y=ld32(0xa76d58);
    for(unsigned i=0;i<count;++i) {
        const auto record=sp+16*(first+i),glyph=ld32(record);
        require(span(glyph,20),"Native number glyph exceeds RAM");
        const auto x=(int(std::int16_t(ld16(record+8)))+1728)*16;
        const auto y=(int(std::int16_t(ld16(record+10)))+1824)*16;
        const auto width=scaled(c,std::int16_t(ld16(glyph+10)),scale_x);
        const auto height=scaled(c,std::int16_t(ld16(glyph+12)),scale_y);
        screen_source::Draw draw;
        draw.textured=true;draw.blend=true;draw.count=2;draw.texture=image;
        draw.vertices[0]=vertex(x,y,0,rgba,unsigned(std::int16_t(ld16(glyph+2)))*16+8,
            unsigned(std::int16_t(ld16(glyph+4)))*16+8);
        draw.vertices[1]=vertex(unsigned(x)+width,unsigned(y)+height,0,rgba,
            unsigned(std::int16_t(ld16(glyph+6)))*16+24,unsigned(std::int16_t(ld16(glyph+8)))*16+24);
        (void)at1_widescreen::session().party_number_xyz(c,position(draw.vertices[0]));
        (void)at1_widescreen::session().party_number_xyz(c,position(draw.vertices[1]));
        at1_widescreen::session().hud_number_draw(c,draw);
        if(charge_run) {
            if(charge)charge(c,glyph,draw);
            at1_battle_numbers_source::place_charge_digit(c,draw);
        }
        material(draw,0x156,rgba);submit(c,draw);
    }
    c.r[23].sd[0]=std::int32_t(first+count);
    c.r[20].sd[0]=std::int32_t(count);
    c.budget-=int(count*140);
}

// 13288C still executes all four original RNG calls before this boundary.
// Their colors and the two authored corner records are ordinary values.
inline void rectangle(Cpu &c) {
    using namespace detail;
    authenticate(Author::rectangle);
    const auto colors=c.r[29].w[0],first=c.r[18].w[0],last=c.r[19].w[0];
    require(span(colors,64) && span(first,16) && span(last,16),"Native font rectangle exceeds RAM");
    const auto rgba=(ld32(colors)&255u)|((ld32(colors+4)&255u)<<8)|
        ((ld32(colors+8)&255u)<<16)|((ld32(colors+12)&255u)<<24);
    screen_source::Draw draw;
    draw.fixed_uv=false;draw.count=2;
    draw.vertices[0]=vertex(ld32(first),ld32(first+4),ld32(first+8),rgba);
    draw.vertices[1]=vertex(ld32(last),ld32(last+4),ld32(last+8),rgba);
    at1_widescreen::session().observe_text_cache_miss(c);
    at1_widescreen::session().observe_text_cache_miss(c);
    material(draw,6,std::uint64_t(rgba)|(std::uint64_t(fp::kOne)<<32));submit(c,draw);
}

inline void bar(Cpu &c) {
    using namespace detail;
    authenticate(Author::bar);
    const auto source=c.r[17].w[0];
    require(span(source,16),"Native bar source exceeds RAM");
    const auto rgba=ld32(source);
    screen_source::Draw draw;
    draw.fixed_uv=false;draw.blend=true;draw.count=2;
    draw.vertices[0]=vertex((int(std::int16_t(ld16(source+4)))+1728)*16,
        (int(std::int16_t(ld16(source+6)))+1824)*16,unsigned(std::int16_t(ld16(source+8))),rgba);
    draw.vertices[1]=vertex((int(std::int16_t(ld16(source+10)))+1728)*16,
        (int(std::int16_t(ld16(source+12)))+1824)*16,unsigned(std::int16_t(ld16(source+14))),rgba);
    (void)at1_widescreen::session().party_bar_xyz(c,position(draw.vertices[0]));
    (void)at1_widescreen::session().party_bar_xyz(c,position(draw.vertices[1]));
    at1_widescreen::session().hud_bar_draw(c,draw);
    at1_battle_hud::record_party_bar(c,draw);
    material(draw,0x46,rgba);submit(c,draw);
}
} // namespace ps2::at1_font_source
