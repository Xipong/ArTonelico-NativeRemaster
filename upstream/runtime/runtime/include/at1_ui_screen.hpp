#pragma once
#include "at1_screen_source.hpp"
#include "at1_sprite_palette_source.hpp"
#include "at1_ui_texture_source.hpp"
#include "at1_capture_source.hpp"
#include "at1_backdrop_source.hpp"
#include "ps2/fpu.hpp"
#include "ps2/mmi.hpp"
#include <bit>
#include <stdexcept>

namespace ps2::at1_ui_screen {
using Writer=at1_ui_texture_source::Writer;
inline std::uint32_t signed_half(unsigned address) {return std::uint32_t(std::int32_t(std::int16_t(ld16(address))));}
inline std::uint64_t xy(unsigned x,unsigned y,unsigned z=0) {
    return std::uint64_t(x)|(std::uint64_t(y)<<16)|(std::uint64_t(z)<<32);
}
inline std::uint64_t xyz(const screen_source::Vertex &v) {
    return std::uint64_t(v.x)|(std::uint64_t(v.y)<<16)|(std::uint64_t(v.z)<<32);
}
inline std::uint64_t uv(const screen_source::Vertex &v) {return std::uint64_t(v.u)|(std::uint64_t(v.v)<<16);}
inline void vertex(screen_source::Vertex &out,std::uint64_t position,std::uint64_t texture,std::uint64_t color) {
    out.x=position&0xffff;out.y=position>>16&0xffff;out.z=position>>32;
    out.u=texture&0x3fff;out.v=texture>>16&0x3fff;
    out.rgba=std::uint32_t(color);out.q=std::bit_cast<float>(std::uint32_t(color>>32));
}
inline screen_source::Draw make(Writer writer,unsigned index,
                                ::at1::display_resources::RasterBand band={}) {
    if(!at1_ui_texture_source::source_matches(writer))
        throw std::runtime_error("Native screen writer source changed");
    constexpr auto table=at1_texture_manager::descriptors,stride=at1_texture_manager::stride;
    if(index>(kRamSize-table-stride)/stride)
        throw std::runtime_error("Native screen image descriptor is out of range");
    screen_source::Draw draw;
    draw.textured=true;draw.blend=true;draw.count=2;
    if(band) {
        draw.texture.tex0=ld64(table+index*stride+32);
        draw.raster_band=std::move(band);
    } else if(index==4)at1_capture_source::texture(draw);
    else {
        draw.texture=at1_ui_texture_source::capture(index,ld64(table+index*stride+32),writer);
        if(index==2 || index==3)draw.surface_lease=at1_display_source::owner.current();
    }
    if(!draw.texture && !draw.raster_band)throw std::runtime_error("Native screen image has no source owner");
    draw.frame=::at1::hud_source::source_frame();
    return draw;
}
inline screen_source::Draw make_sprite(Writer writer,unsigned index,unsigned sprite_flags) {
    auto draw=make(writer,index);
    sprite_palette_source::bind(draw.texture,sprite_flags);
    return draw;
}
inline unsigned capture_extent(bool vertical) {
    const auto &selected=at1_surface_source::selection();const auto &lease=selected.offscreen;
    if(!lease || lease->color.value!=selected.surface)
        throw std::runtime_error("Captured UI texture has no explicit source extent");
    return vertical?lease->spec.height:lease->spec.width;
}
inline void dialogue_frame_corner(unsigned sprite,screen_source::Draw &draw) {
    // These are the four AT_WINDOW1_1 body corners and two speaker-band
    // end caps, not the rectangular fills. All six have their own atlas cell.
    std::array<std::uint16_t,4> cell;
    switch (sprite) {
    case 0x410dd0: cell={0,184,23,207}; break;
    case 0x410df8: cell={48,184,71,207}; break;
    case 0x410e48: cell={0,232,23,255}; break;
    case 0x410e70: cell={48,232,71,255}; break;
    case 0x410d80: cell={72,229,95,255}; break;
    case 0x410da8: cell={120,229,143,255}; break;
    default: return;
    }
    const auto &a=draw.vertices[0],&b=draw.vertices[1];
    const auto [left,top,right,bottom]=cell;
    constexpr scene_source::ImageSource atlas{0xadeae0u+43u*320u,0,0};
    if (ld16(sprite)!=43 || draw.texture.image!=atlas || a.u!=left*16u+8 || a.v!=top*16u+8 ||
        b.u!=right*16u+24 || b.v!=bottom*16u+24 ||
        b.x-a.x!=(right-left+1)*16u || b.y-a.y!=(bottom-top+1)*16u)return;
    draw.linear_cell=cell;
}
inline screen_source::Draw sprite(Cpu &c,Writer writer) {
    const bool stretched=writer==Writer::stretched,burst=writer==Writer::burst;
    const auto source=c.r[burst?16:17].w[0];
    if(source>kRamSize-20)throw std::runtime_error("Native sprite source is out of range");
    auto draw=make_sprite(writer,c.r[stretched?19:18].w[0],ld16(source+14));
    const auto rgbaq=ld64(0xa7a778);const auto z=ld32(0xa7a798);
    const auto x=c.r[stretched?22:burst?22:20].w[0],y=c.r[stretched?23:burst?23:21].w[0];
    const auto w=signed_half(source+10),h=signed_half(source+12);
    const auto uv0=xy((signed_half(source+2)<<4)+8,(signed_half(source+4)<<4)+8);
    std::uint64_t uv1{};
    unsigned x1{},y1{};
    if(stretched) {
        const auto width=c.r[18].w[0],height=c.r[20].w[0];
        mmi::div(c,0,w<<3,width);const auto u=c.lo.w[0];
        if(!width)breakpoint(c,0x114ebc);
        mmi::div(c,0,h<<3,height);const auto v=c.lo.w[0];
        if(!height)breakpoint(c,0x114ee4);
        uv1=xy(((signed_half(source+6)+1)<<4)+u,((signed_half(source+8)+1)<<4)+v);
        x1=x+width;y1=y+height;
    } else if(burst) {
        const auto width=c.r[20].w[0],height=c.r[21].w[0];
        const auto du=std::int32_t(w)>=std::int32_t(width)?1u:0u;
        const auto dv=std::int32_t(h)>=std::int32_t(height)?1u:0u;
        uv1=xy(((signed_half(source+6)+du)<<4)+8,((signed_half(source+8)+dv)<<4)+8);
        x1=x+(width<<4);y1=y+(height<<4);
    } else {
        uv1=xy((signed_half(source+6)<<4)+24,(signed_half(source+8)<<4)+24);
        x1=x+(w<<4);y1=y+(h<<4);
    }
    vertex(draw.vertices[0],xy(x,y,z),uv0,rgbaq);
    vertex(draw.vertices[1],xy(x1,y1,z),uv1,rgbaq);
    if (writer==Writer::sprite)dialogue_frame_corner(source,draw);
    if(stretched || burst)
        screen_source::bound_sprite_cell(draw,ld16(source+2),ld16(source+4),ld16(source+6),ld16(source+8));
    return draw;
}
// 113e98's unrotated branch has already resolved mirroring and source scale.
// The mirrored continuation will reuse s0 for the display owner. Its
// 128-byte source frame has a free halfword after the callee-saved FPRs.
inline void retain_mirrored_sprite_flags(const Cpu &c) {
    st16(c.r[29].w[0]+116,ld16(c.r[16].w[0]+14));
}
inline screen_source::Draw mirrored(const Cpu &c) {
    const auto sp=c.r[29].w[0];const auto rgbaq=ld64(0xa7a778);
    auto draw=make_sprite(Writer::mirrored,c.r[17].w[0],ld16(sp+116));
    vertex(draw.vertices[0],xy(c.r[21].w[0]<<4,c.r[22].w[0]<<4,c.r[23].w[0]),c.r[20].d[0],rgbaq);
    vertex(draw.vertices[1],xy(ld32(sp)<<4,ld32(sp+4)<<4,c.r[30].w[0]),ld64(sp+8),rgbaq);
    // This writer has already consumed its descriptor. It emits the first
    // center and exactly one center beyond the opposite end, in either
    // direction. Recover the cell in the original page before scaling XY.
    const auto interval=[](unsigned a,unsigned b,unsigned exponent) {
        const auto mask=(1u<<exponent)-1u;
        return std::array{(a<b ? a/16 : b/16+1)&mask,(a<b ? b/16-1 : a/16)&mask};
    };
    const auto &a=draw.vertices[0],&b=draw.vertices[1];
    const auto [left,right]=interval(a.u,b.u,(draw.texture.tex0>>26)&15u);
    const auto [top,bottom]=interval(a.v,b.v,(draw.texture.tex0>>30)&15u);
    screen_source::bound_sprite_cell(draw,left,top,right,bottom);
    return draw;
}
inline screen_source::Draw record(const Cpu &c) {
    const auto source=c.r[17].w[0];
    if(source>kRamSize-84 || (source&15))throw std::runtime_error("Invalid source screen record");
    const auto index=ld32(source+80);
    auto draw=make(Writer::record_sprite,index,at1_backdrop_source::take_band(c,index,source));
    std::uint64_t color=std::uint64_t(0x3f800000u)<<32;
    for(unsigned i=0;i<4;++i)color|=std::uint64_t(ld32(source+4*i)&255)<<(8*i);
    for(unsigned i=0;i<2;++i) {
        const auto a=source+16+32*i,b=a+16;
        vertex(draw.vertices[i],xy(ld32(b)&65535,ld32(b+4)&65535,ld32(b+8)),
            xy(ld32(a)&0x3fff,ld32(a+4)&0x3fff),color);
    }
    at1_backdrop_source::surround_band_sprite(c,index,draw.vertices[0].x,draw.vertices[1].x,draw.vertices[1].u);
    return draw;
}
inline std::uint32_t scaled(Cpu &c,unsigned value,unsigned scale) {
    return fp::cvt_w_s(fp::ee::mul(c.fcr31,fp::cvt_s_w(value),ld32(scale)));
}
inline std::uint32_t rotate(Cpu &c,unsigned x,unsigned y,bool horizontal) {
    const auto ax=fp::ee::sub(c.fcr31,fp::cvt_s_w(x-320),ld32(0xa7a79c));
    const auto ay=fp::ee::sub(c.fcr31,fp::cvt_s_w(y-224),ld32(0xa7a794));
    const auto cosine=ld32(0xa7a790),sine=ld32(0xa7a780);
    auto value=horizontal ? fp::ee::madd(c.fcr31,fp::ee::mul(c.fcr31,ax,cosine),ay,sine) :
                            fp::ee::msub(c.fcr31,fp::ee::mul(c.fcr31,ay,cosine),ax,sine);
    value=fp::ee::add(c.fcr31,value,ld32(horizontal?0xa7a79c:0xa7a794));
    value=fp::ee::add(c.fcr31,value,ld32(0x9680a0));
    value=fp::ee::mul(c.fcr31,value,ld32(0x9680a4));
    return fp::cvt_w_s(value);
}
inline screen_source::Draw quad(Cpu &c) {
    const auto source=c.r[16].w[0];
    if(source>kRamSize-20)throw std::runtime_error("Native quad source is out of range");
    auto draw=make_sprite(Writer::quad,c.r[18].w[0],ld16(source+14));
    draw.topology=scene_source::WorldTopology::strip;draw.count=4;
    const auto descriptor=at1_texture_manager::descriptors+c.r[18].w[0]*at1_texture_manager::stride;
    const auto mirror=ld32(0xa7a784);
    const auto u0=signed_half(source+2),v0=signed_half(source+4),u1=signed_half(source+6),v1=signed_half(source+8);
    const auto ou=c.r[18].w[0]==4?capture_extent(false):ld16(descriptor+22);
    const auto ov=c.r[18].w[0]==4?capture_extent(true):ld16(descriptor+24);
    const unsigned us[]{(mirror&1)?((u1+ou)<<4)+8:(u0<<4)+8,
                        (mirror&1)?((u0+ou)<<4)-8:(u1<<4)+24};
    const unsigned vs[]{(mirror&2)?((v1+ov)<<4)+8:(v0<<4)+8,
                        (mirror&2)?((v0+ov)<<4)-8:(v1<<4)+24};
    const bool rotated=fp::key(ld32(0xa7a78c))!=0;
    const auto x=c.r[21].w[0],y=c.r[22].w[0];
    const auto w=signed_half(source+10),h=signed_half(source+12);
    const auto right=x+(rotated?scaled(c,w,0x56e288):w),bottom=y+(rotated?scaled(c,h,0x56e28c):h);
    std::uint64_t color=std::uint64_t(0x3f800000u)<<32;
    for(unsigned i=0;i<4;++i)color|=std::uint64_t(ld32(0xc265d0+4*i)&255)<<(8*i);
    for(unsigned i=0;i<4;++i) {
        const auto sx=(i&1)?right:x,sy=(i&2)?bottom:y;
        const auto px=rotated?rotate(c,sx,sy,true):(sx+1728)<<4;
        const auto py=rotated?rotate(c,sx,sy,false):(sy+1824)<<4;
        // The source's fourth mirrored V lane multiplies the atlas offset.
        const auto v=(i==3 && (mirror&2))?((v0*ov)<<4)-8:vs[(i>>1)&1];
        vertex(draw.vertices[i],xy(px&65535,py&65535,c.r[(i&2)?30:23].w[0]),xy(us[i&1],v),color);
    }
    screen_source::bound_sprite_cell(draw,u0,v0,u1,v1);
    return draw;
}
inline screen_source::Draw tile(const Cpu &c,unsigned kind) {
    const auto sp=c.r[29].w[0];
    const auto source=kind==3?c.r[21].w[0]:ld32(sp+(kind==4?96:124));
    if(source>kRamSize-20)throw std::runtime_error("Native tile source is out of range");
    auto draw=make(Writer::tiled,ld16(source));
    const auto color=ld64(0xa7a778);
    const auto first=kind==3?xy(c.r[19].w[0],c.r[18].w[0]):c.r[17].d[0];
    const auto second=kind==3?xy(c.r[19].w[0]+(signed_half(source+10)<<4),c.r[18].w[0]+(signed_half(source+12)<<4)):c.r[16].d[0];
    const auto uv0=ld64(sp+(kind==3?72:kind==4?104:128));
    const auto uv1=kind==3?ld64(sp+80):c.r[30].d[0];
    vertex(draw.vertices[0],first,uv0,color);vertex(draw.vertices[1],second,uv1,color);
    return draw;
}
inline void publish(Cpu &c,screen_source::Draw &draw) {
    // A translated label can replace the source after the sprite writer.
    // Its own crop, dimensions and sampling policy supersede the stock cell.
    if(draw.paint || draw.caption || draw.canvas || draw.linear_cell)draw.sample_u=draw.sample_v={};
    draw.material.second_context=draw.context!=0;
    const auto consume=screen_source::submit.load(std::memory_order_acquire);
    if(!consume || !consume(c,draw))throw std::runtime_error("Native screen submission failed");
}
} // namespace ps2::at1_ui_screen
