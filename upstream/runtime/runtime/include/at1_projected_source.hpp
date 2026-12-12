#pragma once
#include "at1_source_witness.hpp"

#include "at1_screen_source.hpp"
#include "at1_projected_strip.hpp"
#include "at1_surface_source.hpp"
#include "at1_screen_texture_source.hpp"
#include "at1_effect_camera.hpp"
#include "at1_effect_geometry.hpp"
#include "ps2/generated.hpp"
#include <bit>
#include <stdexcept>
#include <cstring>

namespace ps2::projected_source {
// These seven source authors own their local points, projection and resources.
// Resource callbacks retain source order; projection uses native values rather
// than temporary VU registers, flags and a generated instruction sequence.
inline bool source_matches() noexcept {
    return source_witness::matches<source_witness::Proof::projected_source>();
}
inline void require_source() {
    if(!source_matches())throw std::runtime_error("Projected source author changed");
}
[[noreturn]] inline void retired_continuation() {
    throw std::runtime_error("Retired projected draw continuation");
}
inline unsigned address(unsigned at,unsigned bytes) {
    const auto offset=ram_address::offset(at);
    if(!offset || offset>kRamSize-bytes || (offset&15))
        throw std::runtime_error("Invalid projected source record");
    return offset;
}
inline unsigned context(unsigned value) {
    if(value>1)throw std::runtime_error("Invalid projected material context");
    return value;
}
inline unsigned color(unsigned source) {
    unsigned rgba{};
    for(unsigned i=0;i<4;++i)rgba|=(ld32(source+4*i)&255u)<<(8*i);
    return rgba;
}
inline screen_source::Vertex position(unsigned source,unsigned rgba) {
    screen_source::Vertex out;
    out.x=ld32(source)&65535u;out.y=ld32(source+4)&65535u;out.z=ld32(source+8);out.rgba=rgba;
    return out;
}
inline void fixed_uv(screen_source::Vertex &out,unsigned source) {
    out.u=ld32(source)&16383u;out.v=ld32(source+4)&16383u;
}
inline unsigned projector_author(const Cpu &c) noexcept {
    return projected_strip::projector_author(c.r[31].w[0]);
}
inline effect_math::Vec load_vector(unsigned source) {
    effect_math::Vec out;
    std::memcpy(out.data(),ram_access_range(source&~15u,16),16);return out;
}
// 1C2210 owns this projection for the authored projective strip. Keep the two
// RAM matrices that other source consumers can observe, while eliminating its
// 32 VU multiply/accumulate operations and all temporary register/flag traffic.
inline void prepare_camera(Cpu &c,unsigned context) {
    require_source();
    const auto model=effect_camera::load_matrix(context+16);
    const auto view=effect_camera::load_matrix(context+80);
    const auto projection=effect_camera::load_matrix(context+144);
    const auto world=effect_math::multiply(projection,view);
    const auto combined=effect_math::multiply(world,model);
    for(unsigned i=0;i<4;++i) {
        Reg128 value;
        std::memcpy(&value,world[i].data(),16);st128((context+960+16*i)&~15u,value);
        std::memcpy(&value,combined[i].data(),16);st128((context+208+16*i)&~15u,value);
    }
    set32(c.r[12],context+208);set32(c.r[14],context+960);set32(c.r[15],context+208);
    std::memcpy(c.vu0.vf+20,combined.data(),64);
    effect_camera::loaded(c,context);
}
inline void convert_integer(Cpu &,unsigned output,unsigned source) {
    Reg128 value;
    const auto converted=effect_math::from_integer(load_vector(source));
    std::memcpy(&value,converted.data(),16);st128(output&~15u,value);
}
inline void begin(Cpu &c,unsigned author) {
    require_source();
    const auto size=projected_strip::stack_bytes(author);
    const auto stack=address(c.r[29].w[0]-size,size);
    auto &source=projected_strip::projections[{projected_strip::context(),stack}];
    source={};source.stack=stack;source.record=address(c.r[5].w[0],projected_strip::record_bytes(author));source.author=author;
    source.count=projected_strip::vertex_count(author);source.return_address=c.r[31].d[0];
    std::memcpy(source.matrix.data(),c.vu0.vf+20,64);
    source.time={scene_source::visual_epoch,scene_source::source_time_ns(ps2::now(),kEeClock)};
    if(auto bound=effect_camera::bound(c,c.r[4].w[0],source.matrix)) {
        source.source_camera=bound->source;source.model=bound->model;source.camera=std::move(bound->visual);
    }
}
// The general source helper remains available to unrelated callers. Only the
// seven authenticated author continuations enter this native owner. The
// original helper PC is retained as a scheduler/checkpoint continuation.
inline bool native_projector(Cpu &c,bool resume=false) {
    const auto author=projector_author(c);
    if(!author)return false;
    require_source();
    const auto sp=address(c.r[29].w[0],projected_strip::stack_bytes(author));
    const projected_strip::ProjectionKey key{projected_strip::context(),sp};
    auto &source=projected_strip::projections[key];
    const unsigned base=author==0x15811c?c.r[16].w[0]:0;
    if(!resume) {
        if(!base && source.author!=author) {
            source={};source.stack=sp;source.author=author;
            source.record=address(c.r[author==0x15811c?19:17].w[0],projected_strip::record_bytes(author));
            source.count=projected_strip::vertex_count(author);source.return_address=ld64(sp+projected_strip::return_offset(author));
            std::memcpy(source.matrix.data(),c.vu0.vf+20,64);
        }
        for(unsigned reg:{7u,8u,9u,10u,12u})c.r[reg].d[0]=0;
        c.budget-=6;
        if(c.r[6].sd[0]>0){set32(c.r[11],1);--c.budget;}
    }
    if(source.author!=author || source.stack!=sp || base>=source.count ||
       c.r[6].sd[0]<0 || c.r[6].w[0]>4-base)
        throw std::runtime_error("Invalid native projector continuation");
    auto finish=[&](bool accepted,unsigned cost) {
        set32(c.r[2],accepted?0u:~0u);c.budget-=cost;c.pc=c.r[31].w[0];
        if(!accepted)projected_strip::projections.erase(key);
        return true;
    };
    for(unsigned i=c.r[12].w[0];i<c.r[6].w[0];++i) {
        const auto input=load_vector(c.r[5].w[0]+16*i);
        effect_math::Mat matrix;std::memcpy(matrix.data(),c.vu0.vf+20,64);
        const auto p=effect_math::project(matrix,input);
        const auto slot=base+i;
        source.coherent=source.coherent && source.matrix==matrix;
        source.positions[slot]=input;source.integer[slot]=p.integer;source.mask|=1u<<slot;
        Reg128 packed;std::memcpy(&packed,p.integer.data(),16);
        st128((c.r[4].w[0]+16*i)&~15u,packed);
        c.budget-=19;
        if(std::int32_t(p.integer[3])<0)return finish(false,2);
        c.budget-=3;
        if(std::int32_t(p.integer[0])<0)return finish(false,2);
        c.budget-=3;
        if(p.integer[0]>65535)return finish(false,2);
        c.budget-=3;
        if(std::int32_t(p.integer[1])<0)return finish(false,2);
        c.budget-=2;
        if(p.integer[1]>65535)return finish(false,2);
        const auto x=std::int32_t(p.integer[0]>>4)-1728;
        const auto y=std::int32_t(p.integer[1]>>4)-1824;
        c.r[10].d[0]|=x>=0;c.r[8].d[0]|=x<640;
        c.r[7].d[0]|=y>=0;c.r[9].d[0]|=y<448;
        set32(c.r[12],i+1);c.budget-=18;
        if(i+1<c.r[6].w[0] && c.budget<0 && preempt(c)) {
            c.pc=0x158758u|kUnwind;return true;
        }
    }
    if(!c.r[10].d[0])return finish(false,4);
    if(!c.r[8].d[0])return finish(false,6);
    if(!c.r[7].d[0])return finish(false,8);
    return finish(c.r[9].d[0]!=0,c.r[9].d[0]?10:11);
}
inline void publish(Cpu &c,screen_source::Draw &draw) {
    require_source();
    const auto stack=ram_address::offset(c.r[29].w[0]);
    const auto node=projected_strip::projections.extract({projected_strip::context(),stack});
    if(node) {
        const auto &source=node.mapped();
        bool matches=source.coherent && source.count==draw.count && source.mask==(1u<<source.count)-1;
        for(unsigned i=0;i<draw.count && matches;++i) {
            const auto &v=draw.vertices[i];const auto &p=source.integer[i];
            matches=v.x==(p[0]&65535u) && v.y==(p[1]&65535u) && v.z==p[2];
        }
        if(matches) {
            screen_source::EffectGeometry geometry;
            geometry.positions=std::bit_cast<scene_source::Matrix>(source.positions);
            geometry.projector=std::bit_cast<scene_source::Matrix>(source.matrix);
            geometry.owner=(std::uint64_t(source.author)<<32)|source.record;
            geometry.time=source.time;geometry.source_camera=source.source_camera;
            if(source.source_camera.identity) {
                geometry.model=source.model;
                geometry.camera=source.camera?source.camera:field_camera::detached_visual_snapshot(source.source_camera);
            }
            if(source.author==0x156b64) {
                geometry.texture=screen_source::EffectKey::Texture::integer_w;
                geometry.texture_coordinates=std::bit_cast<scene_source::Matrix>(source.texture);
            }
            screen_source::publish_effect_geometry(draw,std::move(geometry));
        }
    }
    const auto submit=screen_source::submit.load(std::memory_order_acquire);
    if(!submit || !submit(c,draw))throw std::runtime_error("Projected draw was not accepted");
}
inline screen_source::Draw make(scene_source::WorldTopology topology,unsigned count) {
    screen_source::Draw draw;draw.topology=topology;draw.count=count;
    draw.frame=::at1::hud_source::source_frame();return draw;
}
inline void line(Cpu &c) {
    const auto record=address(c.r[17].w[0],68),vertices=address(c.r[29].w[0]+32,32);
    auto draw=make(scene_source::WorldTopology::lines,2);
    draw.context=context(ld32(record+64));draw.blend=true;
    for(unsigned i=0;i<2;++i)draw.vertices[i]=position(vertices+16*i,color(record+16*i));
    publish(c,draw);
}
inline void rectangle(Cpu &c) {
    const auto record=address(c.r[17].w[0],52),vertices=address(c.r[29].w[0]+32,32);
    auto draw=make(scene_source::WorldTopology::rectangle,2);
    draw.context=context(ld32(record+48));draw.fixed_uv=false;
    for(unsigned i=0;i<2;++i)draw.vertices[i]=position(vertices+16*i,color(record));
    publish(c,draw);
}
inline void color_strip(Cpu &c) {
    const auto record=address(c.r[17].w[0],80),vertices=address(c.r[29].w[0]+32,64);
    auto draw=make(scene_source::WorldTopology::strip,4);
    draw.smooth=true;draw.blend=true;draw.fixed_uv=false;
    for(unsigned i=0;i<4;++i)draw.vertices[i]=position(vertices+16*i,ld32(record+4*i));
    publish(c,draw);
}
inline bool projective_strip(Cpu &c) {
    const auto record=address(c.r[17].w[0],152),sp=address(c.r[29].w[0],112);
    const auto ordinal=c.r[12].w[0];
    projected_strip::Progress progress{};
    if(ordinal)progress=projected_strip::take(projected_strip::context(),sp,record,ordinal);
    else {
        screen_source::Draw draw;
        screen_source::bind_texture(draw,ld32(record+144));
        progress.stack=sp;progress.record=record;
        progress.texture=draw.texture;progress.lease=std::move(draw.surface_lease);
        // Preserve the source cursor register without publishing a GIF packet.
        set32(c.r[13],ld32(c.r[16].w[0])+32u);
    }
    for(;;) {
        const auto i=c.r[12].w[0];
        const auto uv=load_vector(record+16+16*i);
        const auto integer_w=ld32(sp+28+16*i);
        const auto divisor=fp::cvt_s_w(integer_w);
        const auto q=fp::div(0x3f800000u,divisor).value;
        if(auto it=projected_strip::projections.find({projected_strip::context(),sp});
           it!=projected_strip::projections.end()) {
            it->second.texture[i]=uv;
            it->second.coherent=it->second.coherent && it->second.integer[i][3]==integer_w;
        }
        auto &v=progress.vertices[progress.count++];
        v.rgba=color(record);
        set32(c.r[14],sp+16*i);
        ld128((c.r[14].w[0]+16u)&~15u,c.r[15]);
        v.x=c.r[15].w[0]&65535u;v.y=c.r[15].w[1]&65535u;v.z=c.r[15].w[2];
        v.s=std::bit_cast<float>(fp::mul(uv[0],q));
        v.t=std::bit_cast<float>(fp::mul(uv[1],q));
        v.q=std::bit_cast<float>(fp::mul(uv[2],q));
        set32(c.r[12],c.r[12].w[0]+1u);
        c.r[15].d[0]=c.r[12].sd[0]<4;
        c.budget-=29;
        if(!c.r[15].d[0]){set32(c.r[13],c.r[13].w[0]+16u);break;}
        set32(c.r[13],c.r[13].w[0]+48u);
        if(c.budget<0 && preempt(c)) {
            projected_strip::save(projected_strip::context(),std::move(progress));
            c.pc=0x156cecu|kUnwind;
            return false;
        }
    }
    auto draw=make(scene_source::WorldTopology::strip,4);
    draw.textured=true;draw.blend=true;draw.fixed_uv=false;
    draw.texture=progress.texture;draw.surface_lease=std::move(progress.lease);
    if(draw.texture.surface && !draw.surface_lease)throw std::runtime_error("Saved projected surface was not restored");
    draw.vertices=progress.vertices;
    publish(c,draw);
    return true;
}
inline void textured_rectangle(Cpu &c) {
    const auto record=address(c.r[17].w[0],83),vertices=address(c.r[29].w[0]+32,32);
    auto draw=make(scene_source::WorldTopology::rectangle,2);
    draw.context=context(ld8(record+82));draw.textured=true;draw.blend=true;
    screen_source::bind_texture(draw,unsigned(std::int32_t(std::int16_t(ld16(record+80)))));
    const auto rgba=color(record);
    for(unsigned i=0;i<2;++i) {
        draw.vertices[i]=position(vertices+16*i,rgba);
        fixed_uv(draw.vertices[i],record+16+16*i);
    }
    publish(c,draw);
}
inline void surface_rectangle(Cpu &c) {
    const auto record=address(c.r[17].w[0],80),vertices=address(c.r[29].w[0]+16,32);
    auto draw=make(scene_source::WorldTopology::rectangle,2);
    draw.textured=true;draw.blend=true;at1_surface_source::texture(draw,c.r[18].d[0]);
    const auto rgba=color(record);
    for(unsigned i=0;i<2;++i) {
        draw.vertices[i]=position(vertices+16*i,rgba);
        fixed_uv(draw.vertices[i],record+16+32*i);
    }
    publish(c,draw);
}
inline void surface_strip(Cpu &c) {
    const auto record=address(c.r[19].w[0],144),vertices=address(c.r[29].w[0]+16,64);
    auto draw=make(scene_source::WorldTopology::strip,4);
    draw.textured=true;draw.blend=true;at1_surface_source::texture(draw,c.r[21].d[0]);
    const auto rgba=color(record);
    for(unsigned i=0;i<4;++i) {
        draw.vertices[i]=position(vertices+16*i,rgba);
        fixed_uv(draw.vertices[i],record+16+16*i);
    }
    publish(c,draw);
}
} // namespace ps2::projected_source
