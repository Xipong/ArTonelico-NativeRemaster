#pragma once
#include "at1_system_menu.hpp"
#include "at1_ui_screen.hpp"
#include "at1_texture_labels.hpp"

namespace ps2::at1_system_menu {
inline unsigned cold_chrome_descriptor(unsigned texture) {
    using namespace at1_texture_manager;
    const auto address=indexed_descriptor(texture);
    if(surface_index(address) || address==at1_glyph_cache::descriptor ||
       ld16(address+82)==1 || image_ready(address))return 0;
    return address;
}

// This native page uses the same immutable texture owners and ordered screen
// consumer as game sprites. It does not create guest widgets or GIF packets.
inline void submit_chrome(Cpu &c,std::span<const ::at1::pc_settings::ChromeSprite> sprites) {
    using namespace ::at1::pc_settings;
    using Context=scene_source::WorldMaterialContext;
    for(const auto &item:sprites) {
        const auto &s=item.source;const auto &r=item.fixed16;
        if(r.width<=0 || r.height<=0 || s.width<=0 || s.height<=0)continue;
        const auto descriptor=at1_texture_manager::indexed_descriptor(unsigned(s.texture));
        if(ld16(descriptor+16)>=2) {
            const auto format=ld16(descriptor+8),bank=std::uint16_t(s.flags&255);
            if(format==0x13 || format==0x14 || format==0x1b || format==0x24 || format==0x2c) {
                if(ld16(descriptor+10)==2)st32(0xc26534,bank);
                else at1_texture_manager::select_palette(descriptor,bank);
            }
        }
        at1_texture_manager::ensure(c,descriptor,false,0,0,0x1163e4);
        if(ld16(descriptor+16)) {
            const auto bank=ld16(descriptor+304);
            at1_texture_manager::ensure(c,descriptor,true,bank,0,0x1163e4);
            st16(descriptor+306,bank);
        }
        auto draw=at1_ui_screen::make(at1_ui_screen::Writer::sprite,unsigned(s.texture));
        auto &material=draw.material.contexts[0];
        material.fields=Context::blend;
        material.blend_value=ld32(0x94b1e0+4*(item.additive?3:1))|
            ((item.mode==SpriteMode::number?0ull:128ull)<<32);
        auto u0=s.u0*16+8,v0=s.v0*16+8;
        auto u1=s.u1*16+24,v1=s.v1*16+24;
        if(item.mode==SpriteMode::stretched) {
            u1=(s.u1+1)*16+(s.width*8)/r.width;
            v1=(s.v1+1)*16+(s.height*8)/r.height;
        } else if(item.mode==SpriteMode::mirrored) {
            const auto width=ld16(descriptor+22);
            u0=(s.u1+width)*16+8;u1=(s.u0+width-1)*16+8;
        } else if(item.mode==SpriteMode::extent) {
            // The original type-5 meter writer uses whole-texel endpoints,
            // choosing the extra endpoint texel only when it is not enlarged.
            u1=(s.u1+(s.width*16>=r.width))*16+8;
            v1=(s.v1+(s.height*16>=r.height))*16+8;
        }
        const auto color=item.mode==SpriteMode::number?
            std::uint64_t(ld32(0xa7a764)|(ld32(0xa7a768)<<8)|(ld32(0xa7a774)<<16)|
                ((ld32(0xa7a778)?ld32(0xa7a778):0x80808080u)&0xff000000u)):ld64(0xa7a778);
        const auto z=item.mode==SpriteMode::number?0u:ld32(0xa7a798);
        at1_ui_screen::vertex(draw.vertices[0],at1_ui_screen::xy(r.x,r.y,z),at1_ui_screen::xy(u0,v0),color);
        at1_ui_screen::vertex(draw.vertices[1],at1_ui_screen::xy(r.x+r.width,r.y+r.height,z),at1_ui_screen::xy(u1,v1),color);
        if(item.caption_source)at1_texture_labels::draw_system_source(c,item.caption_source,draw);
        if(item.mode==SpriteMode::stretched || item.mode==SpriteMode::mirrored || item.mode==SpriteMode::extent)
            screen_source::bound_sprite_cell(draw,s.u0,s.v0,s.u1,s.v1);
        at1_ui_screen::publish(c,draw);
    }
    // Numeric emission deliberately leaves FIX zero. The next ordinary
    // element, when present, publishes its own source-over material.
    if(!sprites.empty() && sprites.back().mode==SpriteMode::number)return;
    // The retail highlight/arrow family restores source-over after its draw.
    // Captions and following game authors inherit that same completed state.
    screen_source::Draw restore;restore.material_only=true;restore.frame=::at1::hud_source::source_frame();
    auto &material=restore.material.contexts[0];material.fields=Context::blend;
    material.blend_value=ld32(0x94b1e4)|(128ull<<32);
    at1_ui_screen::publish(c,restore);
    st32(0xc26520+44,1);st32(0xc26520+48,128);
}
}
