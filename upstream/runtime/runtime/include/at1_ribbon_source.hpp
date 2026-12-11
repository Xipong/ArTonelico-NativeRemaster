#pragma once
#include "at1_source_witness.hpp"

#include "at1_projected_source.hpp"
#include "at1_strip_math.hpp"
#include "at1_effect_geometry.hpp"
#include "at1_effect_camera.hpp"

namespace ps2::ribbon_source {
// The retail ribbon retains its animation and random offsets. Native geometry
// kernels own construction and projection without the VU0 register transport.
// Two completed source pairs live in its EE stack frame, so ordinary CPU/RAM
// checkpoints own every value across resource callbacks and loop preemption.
// These are native Vertex fields, with no tag, register list or output cursor.
inline constexpr unsigned source_frame=672,vertex_words=10,frame_bytes=1024;
inline constexpr unsigned projector_at=832,positions_at=896,model_at=960;

inline void authenticate() {
    if (!source_witness::matches<source_witness::Proof::ribbon_source>())
        throw std::runtime_error("Ribbon source author changed");
}
inline std::uint64_t owner(unsigned object) {return (std::uint64_t(0x2f2944u)<<32)|object;}
inline void born(unsigned object) {authenticate();screen_source::effect_lifetime::begin(owner(object));}
inline void retired(unsigned object) {authenticate();screen_source::effect_lifetime::retire(owner(object));}
inline unsigned address(unsigned at,unsigned bytes) {
    const auto offset=ram_address::offset(at);
    if(!offset || offset>kRamSize-bytes || (offset&3))
        throw std::runtime_error("Invalid ribbon source address");
    return offset;
}
inline void enter(Cpu &c) {
    authenticate();
    const auto sp=ram_address::offset(c.r[29].w[0]);
    if(sp<frame_bytes || sp>kRamSize || (sp&15))
        throw std::runtime_error("Invalid ribbon source stack");
    address(c.r[5].w[0],2084);address(c.r[4].w[0],1160);
}
inline unsigned slot(const Cpu &c,unsigned index) {
    return address(c.r[29].w[0]+source_frame+index*vertex_words*4,vertex_words*4);
}
inline screen_source::Vertex read(const Cpu &c,unsigned index) {
    const auto at=slot(c,index);
    screen_source::Vertex value;
    value.x=ld32(at);value.y=ld32(at+4);value.z=ld32(at+8);value.rgba=ld32(at+12);
    value.u=ld32(at+16);value.v=ld32(at+20);
    value.s=std::bit_cast<float>(ld32(at+24));value.t=std::bit_cast<float>(ld32(at+28));
    value.q=std::bit_cast<float>(ld32(at+32));value.fog=ld32(at+36);
    return value;
}
inline void attributes(Cpu &c) {
    const auto object=address(c.r[17].w[0],2084);
    const auto source=address(ld32(object),44);
    const auto rgba=projected_source::color(source+16);
    // Keep the source FPU operations and order, including both independent S
    // calculations and their final FPU status. No host floating-point shortcut.
    for(unsigned i=0;i<2;++i) {
        const auto at=slot(c,2+i);
        c.f[0]=ld32(object+24);c.f[1]=ld32(object+16);
        c.f[0]=fp::ee::sub(c.fcr31,c.f[0],c.f[1]);
        c.f[0]=fp::ee::mul(c.fcr31,c.f[0],c.f[21]);
        if(!i){c.f[2]=c.r[16].w[0];c.f[2]=fp::cvt_s_w(c.f[2]);}
        c.f[0]=fp::ee::mul(c.fcr31,c.f[0],c.f[2]);
        st32(at+24,c.f[0]);c.f[0]=ld32(object+(i?28:20));
        st32(at+28,c.f[0]);st32(at+32,c.f[20]);
        st32(at+12,rgba);st32(at+16,0);st32(at+20,0);st32(at+36,255);
    }
}
inline void capture_projection(Cpu &c,unsigned source) {
    strip_math::store(c.r[29].w[0]+projector_at,strip_math::matrix(source));
    const auto context=ld32(c.r[29].w[0]+544);
    strip_math::store(c.r[29].w[0]+model_at,strip_math::matrix(context+16));
}
inline effect_math::Projected project(const Cpu &c,unsigned source) {
    return effect_math::project(strip_math::matrix(c.r[29].w[0]+projector_at),strip_math::vector(source));
}
inline void project_to(const Cpu &c,unsigned destination,unsigned source) {
    strip_math::store(destination,project(c,source).integer);
}
inline void projected(Cpu &c,unsigned side,unsigned source) {
    const auto at=slot(c,2+side);
    const auto point=strip_math::vector(source);
    const auto value=effect_math::project(strip_math::matrix(c.r[29].w[0]+projector_at),point);
    st32(at,value.integer[0]&65535u);
    st32(at+4,value.integer[1]&65535u);
    st32(at+8,value.integer[2]&0xffffffu);
    strip_math::store(c.r[29].w[0]+positions_at+16*(2+side),point);
}
inline void complete_pair(Cpu &c) {
    authenticate();
    if(c.r[16].w[0]) {
        screen_source::Draw draw;
        draw.topology=scene_source::WorldTopology::strip;draw.count=4;
        draw.smooth=draw.textured=draw.fog=draw.blend=true;draw.fixed_uv=false;
        draw.frame=::at1::hud_source::source_frame();
        for(unsigned i=0;i<4;++i)draw.vertices[i]=read(c,i);
        const auto record=address(ld32(c.r[29].w[0]+552),20);
        screen_source::bind_texture(draw,unsigned(std::int32_t(std::int16_t(ld16(record)))));
        screen_source::EffectGeometry geometry;
        const auto projector=strip_math::matrix(c.r[29].w[0]+projector_at);
        const auto model=strip_math::matrix(c.r[29].w[0]+model_at);
        geometry.projector=std::bit_cast<scene_source::Matrix>(projector);
        for(unsigned i=0;i<4;++i)
            geometry.positions[i]=effect_math::to_float(strip_math::vector(c.r[29].w[0]+positions_at+16*i));
        if(const auto camera=effect_camera::capture(ld32(c.r[29].w[0]+544),projector,model)) {
            geometry.source_camera=camera->source;geometry.camera=camera->visual;
            geometry.projector=std::bit_cast<scene_source::Matrix>(strip_math::compose(
                std::bit_cast<effect_math::Mat>(camera->source.projection),std::bit_cast<effect_math::Mat>(camera->source.view)));
            for(unsigned i=0;i<4;++i)
                geometry.positions[i]=effect_math::to_float(effect_math::transform(model,effect_math::from_float(geometry.positions[i])));
        }
        geometry.time={scene_source::visual_epoch,scene_source::source_time_ns(ps2::now(),kEeClock)};
        geometry.owner=owner(c.r[17].w[0]);geometry.lifetime=screen_source::effect_lifetime::current(geometry.owner);
        geometry.part=(std::uint64_t(ld32(c.r[29].w[0]+548))<<32)|c.r[16].w[0];
        geometry.depth=screen_source::EffectKey::Depth::integer24;
        screen_source::publish_effect_geometry(draw,std::move(geometry));
        const auto submit=screen_source::submit.load(std::memory_order_acquire);
        if(!submit || !submit(c,draw))throw std::runtime_error("Ribbon draw was not accepted");
    }
    for(unsigned i=0;i<2;++i) {
        const auto to=slot(c,i),from=slot(c,2+i);
        for(unsigned word=0;word<vertex_words;++word)st32(to+4*word,ld32(from+4*word));
        strip_math::store(c.r[29].w[0]+positions_at+16*i,strip_math::vector(c.r[29].w[0]+positions_at+16*(2+i)));
    }
}
[[noreturn]] inline void retired_continuation() {
    throw std::runtime_error("Retired ribbon output continuation");
}
} // namespace ps2::ribbon_source
