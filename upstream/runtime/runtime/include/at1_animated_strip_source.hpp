#pragma once
#include "at1_source_witness.hpp"

#include "at1_projected_source.hpp"
#include "at1_strip_math.hpp"

namespace ps2::animated_strip_source {
// Animation and event order remain in the source author. Native value kernels
// own geometry, projection and clipping. The EE frame retains the projector
// and source points across callbacks, preemption and RAM checkpoints.
inline constexpr unsigned frame_bytes=624,vertices_at=352,vertex_words=10;
inline constexpr unsigned depth_at=472,emit_at=476,count_at=480;
inline constexpr unsigned projector_at=512,positions_at=576;
inline void authenticate() {
    if (!source_witness::matches<source_witness::Proof::animated_strip>())
        throw std::runtime_error("Animated source strip changed");
}
inline unsigned address(unsigned at,unsigned bytes) {
    at=ram_address::offset(at);
    if(!at || (at&3u) || bytes>kRamSize || at>kRamSize-bytes)
        throw std::runtime_error("Invalid animated strip source address");
    return at;
}
inline void enter(Cpu &c) {
    authenticate();const auto stack=ram_address::offset(c.r[29].w[0]);
    if(stack<frame_bytes || stack>kRamSize || (stack&15u))
        throw std::runtime_error("Invalid animated strip source stack");
    address(c.r[6].w[0],60988);
}
inline bool retained(const Cpu &c) {return ld8(address(c.r[17].w[0],352)+29)!=0;}
inline unsigned frame(const Cpu &c,unsigned offset,unsigned bytes=4) {
    return address(c.r[29].w[0]+offset,bytes);
}
inline unsigned slot(const Cpu &c,unsigned index) {
    return frame(c,vertices_at+index*vertex_words*4,vertex_words*4);
}
inline void begin(Cpu &c) {st32(frame(c,count_at),0);}
inline void texture_coordinates(Cpu &c) {
    if(retained(c)) {st128(c.r[22].w[0]&~15u,c.r[8]);return;}
    const auto at=slot(c,2);
    st32(at+24,c.r[8].w[0]);st32(at+28,c.r[8].w[1]);st32(at+32,c.r[8].w[2]);
    st32(at+16,0);st32(at+20,0);st32(at+36,0);
}
inline void texture_s(Cpu &c) {
    st32(retained(c)?address(c.r[22].w[0],4):slot(c,2)+24,c.f[0]);
}
// The source rotation helper approximates sine with its authored polynomial
// and obtains the other component by sqrt(1-s*s). Keep that evaluation and
// EE angle arithmetic; host sin/cos would change clipped/sorted endpoints.
inline effect_math::Mat rotation(Cpu &c,unsigned axis) {
    c.f[0]=0;fpu_compare(c,fp::key(c.f[12])<fp::key(c.f[0]));
    const bool negative=c.fcr31&kFpuCondition;
    c.f[0]=0x3fc90fdbu;
    c.f[12]=negative ? fp::ee::add(c.fcr31,c.f[0],c.f[12]) : fp::ee::sub(c.fcr31,c.f[0],c.f[12]);
    const auto angle=c.f[12],square=fp::mul(angle,angle);
    auto terms=effect_math::scale(strip_math::vector(0x8c8940u),angle);
    terms=effect_math::scale(terms,square);
    for(unsigned i=0;i<3;++i)terms[i]=fp::mul(terms[i],square);
    auto cosine=fp::add(fp::add(0,angle),terms[3]);
    for(unsigned i=0;i<2;++i)terms[i]=fp::mul(terms[i],square);
    cosine=fp::add(cosine,terms[2]);
    terms[0]=fp::mul(terms[0],square);
    cosine=fp::add(fp::add(cosine,terms[1]),terms[0]);
    cosine=fp::add(0,cosine);
    auto sine=fp::add(0,fp::sqrt(fp::sub(fp::kOne,fp::mul(cosine,cosine))));
    sine=negative ? fp::sub(0,sine) : fp::add(0,sine);
    effect_math::Mat result{};
    for(unsigned i=0;i<4;++i)result[i][i]=fp::kOne;
    const auto a=(axis+1)%3,b=(axis+2)%3;
    result[a][a]=cosine;result[a][b]=sine;
    result[b][a]=fp::sub(0,sine);result[b][b]=cosine;
    return result;
}
inline void rotate(Cpu &c,unsigned axis) {
    const auto destination=c.r[4].w[0],source=c.r[5].w[0];
    strip_math::store(destination,strip_math::compose(rotation(c,axis),strip_math::matrix(source)));
    set32(c.r[4],destination+64);set32(c.r[5],source+64);set32(c.r[7],0);
}
inline void rotate_xyz(Cpu &c) {
    const auto destination=c.r[4].w[0],source=c.r[5].w[0],angles=c.r[6].w[0];
    // Match the source's Z, X, Y order, including tests of zero angles.
    bool first=true;
    for(unsigned axis:{2u,0u,1u}) {
        c.f[12]=ld32(angles+4*axis);c.f[0]=0;
        fpu_compare(c,fp::key(c.f[12])==fp::key(c.f[0]));
        if(c.fcr31&kFpuCondition)continue;
        set32(c.r[4],destination);set32(c.r[5],first?source:destination);
        rotate(c,axis);first=false;
    }
}
inline void bind_camera(Cpu &c) {
    const auto parent=strip_math::matrix(c.r[4].w[0]);
    const auto view=strip_math::compose(strip_math::matrix(0xc268b0u),parent);
    strip_math::store(0xc26930u,strip_math::compose(strip_math::matrix(0xc26870u),view));
}
inline void capture_projection(Cpu &c,unsigned left,unsigned right) {
    strip_math::store(frame(c,projector_at,64),strip_math::compose(strip_math::matrix(left),strip_math::matrix(right)));
}
inline void color(Cpu &c,unsigned source) {
    const auto value=strip_math::vector(source);
    effect_math::Vec converted;
    unsigned rgba{};
    for(unsigned i=0;i<4;++i) {
        converted[i]=fp::to_fixed(value[i],0);
        rgba|=(converted[i]&255u)<<(8*i);
    }
    if(retained(c))strip_math::store(c.r[22].w[0]+16,converted);
    else st32(slot(c,2)+12,rgba);
}
inline unsigned projected(Cpu &c,unsigned source) {
    const auto point=strip_math::vector(source);
    const auto value=effect_math::project(strip_math::matrix(frame(c,projector_at,64)),point);
    auto converted=value.integer;
    converted[2]=fp::to_fixed(value.divided[2],4);
    if(retained(c))strip_math::store(c.r[22].w[0]+32,converted);
    else {
        const auto at=slot(c,2);
        st32(at,converted[0]&65535u);st32(at+4,converted[1]&65535u);
        st32(at+8,(converted[2]>>4)&0xffffffu);st32(frame(c,depth_at),converted[3]);
        strip_math::store(frame(c,positions_at+32,16),point);
    }
    // The source tests sticky zero/sign after: perspective xyz, x/y/w-1,
    // and 4096-x/y. Evaluate precisely those numerical results; no MAC/status
    // register or unrelated vector lane participates in clipping.
    unsigned flags{};
    const auto include=[&](unsigned v) {
        if(!(v&0x7f800000u))flags|=0x40u;
        if(v&0x80000000u)flags|=0x80u;
    };
    for(unsigned i=0;i<3;++i)include(value.divided[i]);
    include(fp::sub(value.divided[0],0));include(fp::sub(value.divided[1],0));
    include(fp::sub(value.divided[3],fp::kOne));
    include(fp::sub(0x45800000u,value.divided[0]));include(fp::sub(0x45800000u,value.divided[1]));
    return flags;
}
inline unsigned depth_key(const Cpu &c) {
    return ld32(retained(c)?address(c.r[22].w[0]+44,4):frame(c,depth_at));
}
inline void clipped(Cpu &c,bool value) {
    if(retained(c))st32(address(c.r[22].w[0]+44,4),value?32768u:0u);
    else st32(frame(c,emit_at),!value);
}
inline screen_source::Vertex read(const Cpu &c,unsigned index) {
    std::array<std::uint32_t,vertex_words> words;
    std::memcpy(words.data(),ram_access_range(slot(c,index),sizeof(words)),sizeof(words));
    return {words[0],words[1],words[2],words[3],words[4],words[5],std::bit_cast<float>(words[6]),
        std::bit_cast<float>(words[7]),std::bit_cast<float>(words[8]),std::uint8_t(words[9])};
}
inline screen_source::Draw make(unsigned index) {
    screen_source::Draw draw;draw.topology=scene_source::WorldTopology::triangles;draw.count=3;
    draw.smooth=draw.textured=draw.blend=true;draw.fixed_uv=false;
    draw.frame=::at1::hud_source::source_frame();screen_source::bind_texture(draw,index);return draw;
}
inline void publish(Cpu &c,const screen_source::Draw &draw) {
    authenticate();
    const auto consume=screen_source::submit.load(std::memory_order_acquire);
    if(!consume || !consume(c,draw))throw std::runtime_error("Animated source strip was not accepted");
}
inline void complete(Cpu &c) {
    const auto count=ld32(frame(c,count_at));
    if(count>=2 && ld32(frame(c,emit_at))) {
        auto draw=make(ld32(frame(c,252)));
        draw.vertices[0]=read(c,count&1u);draw.vertices[1]=read(c,(count&1u)^1u);draw.vertices[2]=read(c,2);
        publish(c,draw);
    }
    constexpr auto bytes=vertex_words*4;
    const auto history=frame(c,vertices_at,3*bytes);
    if(count)move_ram(history,history+bytes,2*bytes);
    else move_ram(history+bytes,history+2*bytes,bytes);
    st32(frame(c,count_at),count+1);
}
// The deferred source keeps two completed vertices per object for its real
// depth sort. 12F450 invokes this owner in that order; these records have no
// output header, capacity or cursor and remain necessary game geometry.
inline screen_source::Vertex source_vertex(unsigned at) {
    at=address(at,48);screen_source::Vertex out;
    out.s=std::bit_cast<float>(ld32(at));out.t=std::bit_cast<float>(ld32(at+4));out.q=std::bit_cast<float>(ld32(at+8));
    out.rgba=projected_source::color(at+16);out.x=ld32(at+32)&65535u;out.y=ld32(at+36)&65535u;
    out.z=(ld32(at+40)>>4)&0xffffffu;out.fog=std::uint8_t(ld32(at+44)>>4);return out;
}
inline void retained_strip(Cpu &c) {
    authenticate();const auto first=address(c.r[16].w[0],128),next=address(ld32(first+16),128);
    const std::array<unsigned,4> records{first+32,first+80,next+32,next+80};
    const bool first_triangle=!(ld32(records[2]+44)&32768u);
    const bool second_triangle=!(ld32(records[3]+44)&32768u);
    if(!first_triangle && !second_triangle)return;
    auto draw=make(c.r[18].w[0]);
    const auto left=source_vertex(records[1]),right=source_vertex(records[2]);
    if(first_triangle) {
        draw.vertices[0]=source_vertex(records[0]);draw.vertices[1]=left;draw.vertices[2]=right;
        publish(c,draw);
    }
    if(second_triangle) {
        draw.vertices[0]=right;draw.vertices[1]=left;draw.vertices[2]=source_vertex(records[3]);
        publish(c,draw);
    }
}
[[noreturn]] inline void retired_continuation() {
    throw std::runtime_error("Retired animated strip output continuation");
}
} // namespace ps2::animated_strip_source
