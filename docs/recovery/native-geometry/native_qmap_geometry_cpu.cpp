#include "at1_qmap_geometry.hpp"
#include <vector>
#include <cassert>
#include <cstring>
#include <stdexcept>

namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(unsigned,unsigned,const char*){throw std::runtime_error("watch");}
std::uint8_t slow_ld8(unsigned){throw std::runtime_error("device read");}
std::uint16_t slow_ld16(unsigned){throw std::runtime_error("device read");}
std::uint32_t slow_ld32(unsigned){throw std::runtime_error("device read");}
std::uint64_t slow_ld64(unsigned){throw std::runtime_error("device read");}
void slow_ld128(unsigned,Reg128&){throw std::runtime_error("device read");}
void slow_st8(unsigned,std::uint8_t){throw std::runtime_error("device write");}
void slow_st16(unsigned,std::uint16_t){throw std::runtime_error("device write");}
void slow_st32(unsigned,std::uint32_t){throw std::runtime_error("device write");}
void slow_st64(unsigned,std::uint64_t){throw std::runtime_error("device write");}
void slow_st128(unsigned,const Reg128&){throw std::runtime_error("device write");}
void bad_entry(Cpu&,unsigned){throw std::runtime_error("unexpected source entry");}
bool preempt(Cpu&){return true;}
std::vector<unsigned> calls;
unsigned stop_at=0;
void dispatch(Cpu &c,unsigned,unsigned) {
    calls.push_back(c.pc);
    if(c.pc==stop_at)return;
    if(c.pc==0x10694c) {st32(c.r[4].w[0],0x40000);st32(c.r[4].w[0]+48,0);}
    else if(c.pc==0x19de6c||c.pc==0x19df70||c.pc==0x10e02c||c.pc==0x10e194||c.pc==0x10d954||c.pc==0x10cbd4||c.pc==0x10cd80) {}
    else if(c.pc==0x80000)st8(c.r[4].w[0]+3,63);
    else throw std::runtime_error("old projector/geometry writer invoked");
    c.pc=c.r[31].w[0];
}
}
namespace {
using namespace ps2;
namespace geometry=ps2::at1_geometry;
namespace qmap=ps2::at1_qmap_geometry;
constexpr unsigned root=0x10000,writer=0x11000,source=0x12000,stream=0x30000,stack=0x1f00000;
Cpu setup(bool quad) {
    calls.clear();stop_at=0;Cpu c{};c.budget=10000;c.vu0.vf[0].w[3]=fp::kOne;
    set32(c.r[29],stack);set32(c.r[31],0xdead0000);set32(c.r[4],root);set32(c.r[5],source);
    st32(root,writer);st32(writer,stream);st32(writer+48,0);st32(0x58eba8,0);
    st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);st32(0xa77cec,0x3f800000);st32(0xa77cf8,0x3f800000);
    for(unsigned i=0;i<4;++i) {c.vu0.vf[20+i].f[i]=1;st32(0xc265d0+4*i,32*(i+1));}
    c.vu0.vf[23].f[0]=1728;c.vu0.vf[23].f[1]=1824;
    for(unsigned i=0;i<(quad?4u:2u);++i) {
        st32(source+12*i,std::bit_cast<unsigned>(i&1?1000.f:-2000.f));
        st32(source+12*i+4,std::bit_cast<unsigned>(i<(quad?2u:1u)?-1900.f:900.f));
        st32(source+12*i+8,std::bit_cast<unsigned>(100.f+i));
        st16(source+(quad?48:24)+4*i,16*(i&1?16:0));st16(source+(quad?50:26)+4*i,16*(i<2?0:16));
    }
    st16(source+(quad?64:32),1);st8(source+(quad?66:34),3);st8(source+(quad?67:35),0);
    st32(source+(quad?68:36),0);st8(source+(quad?72:40),255);
    constexpr unsigned texture=0xadeae0+320;
    st32(texture,17);st32(texture+4,1);st16(texture+16,0);st16(texture+26,19);
    st64(texture+32,0x12345000000999ull);st16(texture+304,1);st16(texture+306,1);
    return c;
}
geometry::Draw read(unsigned at) {
    assert(geometry::envelope(ld64(at),ld64(at+8)));geometry::Pending pending{};
    auto total=unsigned(ld64(at)&0x7fff);
    for(unsigned i=0;i<total;++i)assert(geometry::append(pending,i,total,{g_ram+at+16+16*i,16})==(i+1==total));
    return pending.draw;
}
void render(Cpu &c,bool quad,unsigned depth=0) {qmap::render(c,quad?0x15c33c:0x15bcb0,depth,quad);}
}
#ifndef AT1_QMAP_RETAIL_TEST
int main() {
    using namespace ps2;
    st64(0x992c58,(0x176ull<<47));st64(0x992c68,(0x376ull<<47));
    st64(0x992c78,(0x174ull<<47));st64(0x992c88,(0x374ull<<47));
    ::at1::camera::publish_x_scale(.75f);
    for(bool quad:{false,true}) {
        auto c=setup(quad);render(c,quad);auto draw=read(stream);
        assert(c.pc==0xdead0000&&c.r[29].w[0]==stack);
        assert(draw.header.count==(quad?4:2)&&draw.header.x_scale==.75f);
        assert(draw.vertices[0].x==-2000&&draw.vertices[0].y==-1900);
        assert(draw.vertices[1].x==1000&&draw.vertices[1].z==101);
        assert(draw.vertices[0].rgba==0x80604020&&draw.vertices[0].fog==255);
        assert(draw.header.tex0==0x12345000000999ull);
        assert(calls==std::vector<unsigned>({quad?0x19df70u:0x19de6cu,0x10d954}));
        unsigned draws=0;geometry::shapes(draw,[&](const auto &){++draws;});assert(draws==(quad?2:1));
    }
    {
        auto c=setup(true);st16(0xadeae0+320+16,2);st32(0xadeae0+320+4,0xffffffff);
        st32(0x58eba8,0x80000);st32(writer+48,510);render(c,true);
        const auto draw=read(0x40000);assert(draw.vertices[0].fog==63);
        assert(calls==std::vector<unsigned>({0x19df70,0x80000,0x10e02c,0x10e194,0x10d954,0x10cd80,0x10694c}));
        assert(ld32(writer+48)==geometry::qwords(draw.header.count));
    }
    {
        auto c=setup(false);st32(writer+48,510);stop_at=0x10694c;render(c,false);
        assert(c.pc==0x10694c&&c.r[29].w[0]==stack-qmap::detail::frame_bytes);
        ::at1::camera::publish_x_scale(.5f);st32(source,std::bit_cast<unsigned>(10000.f));
        st32(writer,0x40000);stop_at=0;qmap::render(c,0x15c258,0,false);
        const auto draw=read(0x40000);assert(draw.header.x_scale==.75f&&draw.vertices[0].x==-2000);
        assert(c.pc==0xdead0000&&c.r[29].w[0]==stack);
        assert(calls==std::vector<unsigned>({0x19de6c,0x10d954,0x10694c}));
    }
    {
        auto c=setup(true);set32(c.r[16],0x15000);set32(c.r[31],0x15f7b0);
        st32(0x15000,0x15100);st8(0x15000+32,1);st32(0x15000+36,source);
        st32(0x15100,0x15200);st16(0x15100+8,0);st32(0x15100+12,50);
        st16(0x15200,1);st16(0x15200+2,0);st16(0x15200+4,0);st16(0x15200+6,15);st16(0x15200+8,15);
        st16(0x15200+10,16);st16(0x15200+12,16);render(c,true);
        const auto draw=read(stream);assert(draw.header.flags&geometry::atlas_cell);assert(draw.header.cell.right==15);
        assert(c.r[16].w[0]==0x15000&&c.pc==0x15f7b0);
    }
}

#endif
