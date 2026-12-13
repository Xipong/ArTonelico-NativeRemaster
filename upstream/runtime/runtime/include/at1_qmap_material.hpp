#pragma once

#include "at1_field_rooms.hpp"
#include "at1_screen_material_source.hpp"

namespace ps2::at1_qmap_material {

using Blend=at1_field_rooms::Rooms::QmapBlend;
enum class AddressMode : unsigned { repeat, clamp_to_edge };
enum class BlendPass : unsigned { source_over=1, additive=3 };

inline bool is_surface(int slot) noexcept {
    return slot>=2 && slot<=4;
}

// Field meshes and Qmap cells resume at the same three material boundaries.
// Their table lookups write different guest registers. Re-read the handle
// after each callback, which may change the descriptor or even its owner.
inline bool prepare_texture(Cpu &c,unsigned pc,const auto &flow,unsigned display_reg,
        unsigned data_reg,unsigned handle_at,unsigned palette_at,const auto &table,const auto &invoke) {
    auto &r=c.r;
    const auto slot=[&] {return std::int16_t(ld16(r[data_reg].w[0]+handle_at));};
    if(pc!=flow.clut && pc!=flow.upload) {
        const auto index=slot();
        if(is_surface(index))return true;
        if(ld16(table(index)+16)>=2) {
            r[4].d[0]=r[display_reg].d[0];
            r[5].sd[0]=std::int8_t(ld8(r[data_reg].w[0]+palette_at));
            if(!invoke(0x10e194,flow.clut))return false;
        }
    }
    const auto upload=[&](unsigned target,unsigned resume,int index) {
        r[4].d[0]=r[display_reg].d[0];
        r[5].sd[0]=index;
        return invoke(target,resume);
    };
    if(pc!=flow.upload) {
        const auto index=slot();
        if(is_surface(index))return true;
        if(!at1_texture_manager::image_ready(table(index)) && !upload(0x10cbd4,flow.upload,index))return false;
    }
    const auto index=slot();
    if(is_surface(index))return true;
    const auto texture=table(index);
    return !ld16(texture+16) ||
        (at1_texture_manager::palette_ready(texture) && ld16(texture+304)==ld16(texture+306)) ||
        upload(0x10cd80,flow.palette,index);
}

inline bool sampler_matches(unsigned context,AddressMode mode) {
    const auto address_mode=unsigned(mode);
    return ld32(context+656)==address_mode && ld32(context+660)==address_mode;
}

inline void set_sampler(Cpu &c,unsigned context,AddressMode mode) {
    const auto address_mode=unsigned(mode);
    scene_source::WorldMaterial material;
    auto &state=material.values.contexts[0];
    state.fields=scene_source::WorldMaterialContext::clamp;
    state.clamp_value=address_mode | (address_mode<<2);
    screen_material_source::publish(c,material);
    const auto cache=screen_material_source::material_cache;
    st32(cache+60,address_mode);
    st32(cache+64,address_mode);
    for(unsigned i=68;i<84;i+=4)st32(cache+i,0);
    st32(context+656,address_mode);
    st32(context+660,address_mode);
}

inline void set_blend(Cpu &c,BlendPass pass) {
    scene_source::WorldMaterial material;
    auto &state=material.values.contexts[0];
    state.fields=scene_source::WorldMaterialContext::blend;
    state.blend_value=(128ull<<32) | (pass==BlendPass::additive ? 0x48u : 0x44u);
    screen_material_source::publish(c,material);
    st32(screen_material_source::material_cache+44,unsigned(pass));
    st32(screen_material_source::material_cache+48,128);
}

// Keep the source scheduler charge until its remaining consumers migrate.
// The actions publish at the same point in that interval.
inline void blend_callback(Cpu &c,Blend blend,BlendPass pass) {
    if(blend==Blend::additive) {
        c.budget-=15;
        set_blend(c,pass);
        c.budget-=59;
    } else {
        c.budget-=7;
    }
}

inline void begin_blend(Cpu &c,Blend blend) {
    c.budget-=33;
    if(blend!=Blend::inherit) {
        c.budget-=6;
        blend_callback(c,blend,BlendPass::additive);
        --c.budget;
    }
    c.budget-=11;
}

inline void begin_visible(Cpu &c,unsigned context,Blend blend) {
    constexpr auto mode=AddressMode::clamp_to_edge;
    if(sampler_matches(context,mode)) {
        c.budget-=33;
    } else {
        c.budget-=33+(ld32(context+656)==unsigned(mode) ? 3 : 0);
        set_sampler(c,context,mode);
        c.budget-=95;
    }
    c.budget-=3; // the item advances from sampler setup to material
    begin_blend(c,blend);
}

inline void finish_visible(Cpu &c,Blend blend) {
    c.budget-=9;
    if(blend!=Blend::inherit) {
        c.budget-=6;
        blend_callback(c,blend,BlendPass::source_over);
        --c.budget;
    }
}

inline bool apply_hidden(Cpu &c,unsigned context,unsigned placement,bool depth_lane) {
    const auto blend=at1_field_rooms::rooms.qmap_material(placement);
    if(!blend)return false;
    c.budget-=2;
    begin_blend(c,*blend);
    if(depth_lane) {
        constexpr auto mode=AddressMode::repeat;
        c.budget-=18+(ld32(context+656)==0 ? 3 : 0);
        if(!sampler_matches(context,mode)) {
            c.budget-=9;
            set_sampler(c,context,mode);
            c.budget-=89;
        }
    }
    finish_visible(c,*blend);
    if(depth_lane)c.budget-=7;
    return true;
}

inline unsigned first_rejected(unsigned nested, bool depth, unsigned context) {
    return at1_field_rooms::rooms.first_rejected(nested, depth, context);
}

inline unsigned next_rejected(unsigned placement) {
    return at1_field_rooms::rooms.next_rejected(placement);
}

inline bool visit_hidden(Cpu& c, bool depth) {
    if (!apply_hidden(c, c.r[17].w[0], c.r[16].w[0], depth)) return false;
    if (!depth) set32(c.r[16], next_rejected(c.r[16].w[0]));
    return true;
}

} // namespace ps2::at1_qmap_material
