#pragma once

#include "at1_projected_source.hpp"

namespace ps2::animated_strip_source {
// Original animation, VU0 projection, clipping and ordering remain in the
// source author. Its expanded EE frame owns the two preceding native vertices
// and the current one across game callbacks, preemption and RAM checkpoints.
inline constexpr unsigned frame_bytes=512,vertices_at=352,vertex_words=10;
inline constexpr unsigned depth_at=472,emit_at=476,count_at=480;
inline constexpr auto proof=source_memory_revision::Proof::animated_strip;
inline void authenticate() {
    constexpr std::array<std::array<unsigned,3>,3> witnesses{{
        {0x169470,0x11e8,0xcf8b34f1},{0x16bd04,0x250,0xaaf781ce},
        {0xa77ff0,16,0xcf1ec393}}};
    static_assert([=] {
        for(const auto &[first,size,hash]:witnesses) {
            (void)hash;
            if(!(first<0x800000 ? source_memory_revision::covers_code(proof,first,size) :
                                 source_memory_revision::covers_data(proof,first,size)))return false;
        }
        return true;
    }());
    static source_memory_revision::CachedCheck check;
    if(!check.matches(source_memory_revision::revision(ram_identity(),proof),[=] {
        for(const auto &[first,size,expected]:witnesses) {
            unsigned hash=ram_source_hash(first,size);
            if(hash!=expected)return false;
        }
        return true;
    }))throw std::runtime_error("Animated source strip changed");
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
inline void color(Cpu &c) {
    if(retained(c)) {st128((c.r[22].w[0]+16)&~15u,c.vu0.vf[5]);return;}
    unsigned rgba{};for(unsigned i=0;i<4;++i)rgba|=(c.vu0.vf[5].w[i]&255u)<<(8*i);
    st32(slot(c,2)+12,rgba);
}
inline void projected(Cpu &c) {
    if(retained(c)) {st128((c.r[22].w[0]+32)&~15u,c.vu0.vf[6]);return;}
    const auto at=slot(c,2);
    st32(at,c.vu0.vf[6].w[0]&65535u);st32(at+4,c.vu0.vf[6].w[1]&65535u);
    st32(at+8,(c.vu0.vf[6].w[2]>>4)&0xffffffu);st32(frame(c,depth_at),c.vu0.vf[6].w[3]);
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
    draw.frame=::at1::hud_source::source_frame();projected_source::descriptor_texture(draw,index);return draw;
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
