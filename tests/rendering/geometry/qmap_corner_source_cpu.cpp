// Exact retail local writers are the oracle for source vertices, fog and
// material calls. The production owner publishes an immutable mesh reference
// and pose; the old packet path exists only in the generated test oracle.
#include "at1_qmap_atlas.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};unsigned g_watch_base{},g_watch_end{};
bool preempt(Cpu &){return false;}
void watch_hit(unsigned,unsigned,const char*){std::abort();}
#define LOAD(N,T) T slow_ld##N(unsigned){std::abort();}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(unsigned,T){std::abort();}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(unsigned,Reg128&){std::abort();}
void slow_st128(unsigned,const Reg128&){std::abort();}
void bad_entry(Cpu&,unsigned pc){throw std::runtime_error("unexpected native continuation "+std::to_string(pc));}
}
using namespace ps2;
namespace {
constexpr unsigned display=0x1800000,bank=0x1810000,context=0x1820000;
constexpr unsigned slot=0x1830000,descriptor=0x1840000,row=0x1850000,data=0x1860000,stack=0x1f00000;
constexpr unsigned returned=0x12345678,callback=0x1230000;
std::vector<std::array<unsigned,4>> calls;
std::vector<scene_source::WorldDraw> draws;
std::vector<scene_source::MaterialTail> tails;
unsigned callback_count{},yield_at{},active_kind{};
bool oracle{};
void check(bool value,const char *what) {if(!value)throw std::runtime_error(what);}
void material(Cpu &c,unsigned target) {
    std::array<unsigned,4> observed{target};
    switch(target) {
    case 0x19de6c: case 0x19df70:
        observed[1]=c.r[5].w[0];
        // Controlled real source mutation: both owners invoke this original
        // game callback before selecting the same fog/material state.
        st16(data+(active_kind==0 ? 36 : 68),1);
        st8(data+(active_kind==0 ? 44 : 76),173);
        break;
    case callback:
        observed[1]=c.r[5].w[0];
        st8(c.r[4].w[0]+3,197);break;
    case 0x10e02c:
        observed[1]=c.r[5].w[0];observed[2]=c.r[6].w[0];observed[3]=c.r[7].w[0];break;
    case 0x10e194:
        observed[1]=c.r[4].w[0];observed[2]=c.r[5].w[0];
        st32(0xc26534,c.r[5].w[0]);break;
    case 0x10cd80: {
        observed[1]=c.r[4].w[0];observed[2]=c.r[5].w[0];
        const auto texture=0xadeae0+320*c.r[5].w[0];
        st16(texture+306,ld16(texture+304));break;
    }
    case 0x10d954: case 0x10cbd4:
        observed[1]=c.r[4].w[0];observed[2]=c.r[5].w[0];break;
    case 0x10694c:
        // The resident owner flushes pending material bytes before the typed
        // queue boundary; it never reserves or appends a vertex packet.
        check(c.r[4].w[0]==display,"flush display");
        st32(display,bank);st32(display+48,0);c.pc=c.r[31].w[0];return;
    default:throw std::runtime_error("unexpected material target "+std::to_string(target));
    }
    calls.push_back(observed);++callback_count;
    // Both callbacks are allowed to clobber a1. In particular the CLUT
    // routine leaves its selector there, not the next texture-table index.
    if(target==0x10e02c || target==0x10e194) set32(c.r[5],0x00c265d0);
    c.pc=(!oracle && callback_count==yield_at) ? 0xfeed0000u : c.r[31].w[0];
}
bool submitted(Cpu&,unsigned owner,const scene_source::WorldDraw &draw) {
    check(owner==display,"submission display");check(scene_source::valid(draw),"valid native source");
    check(ld32(display)==ld32(display+4),"material flush precedes source");
    draws.push_back(draw);return true;
}
bool material_retired(Cpu&,unsigned owner,const scene_source::MaterialTail &tail) {
    check(owner==display && draws.size()==tails.size()+1,"ordered source material tail");
    tails.push_back(tail);return true;
}
}
namespace ps2 {
void dispatch(Cpu &c,unsigned,unsigned){material(c,c.pc);}
void call(Cpu &c,unsigned target,unsigned){material(c,target);}
}
static void test_callee(Cpu &c,unsigned unit,unsigned entry) {
    unsigned target=0;
    if(unit==0x27)target=entry==155 ? 0x19de6c : entry==157 ? 0x19df70 : 0;
    if(unit==3) {
        switch(entry) {
        case 205:target=0x10e02c;break;case 209:target=0x10e194;break;
        case 175:target=0x10d954;break;case 92:target=0x10cbd4;break;case 108:target=0x10cd80;break;
        }
    }
    if(unit==1 && entry==259)target=0x10694c;
    material(c,target);
}
#include "retail_qmap_world_oracle.inc"

static Cpu seed(unsigned kind,bool fog_callback=true) {
    active_kind=kind;
    constexpr std::array<unsigned,5> handle{32,64,20,40,20},flags{36,68,30,50,24},fog{37,69,31,51,44};
    constexpr unsigned texture=0xadeae0+320*7;
    std::fill(PS2_RAM+data,PS2_RAM+data+128,0);
    st32(display,bank+16);st32(display+4,bank);st32(display+48,1);
    st32(context,display);st32(slot,descriptor);st8(slot+32,std::uint8_t(kind));st32(slot+36,data);
    st32(descriptor,row);st16(descriptor+8,0);st32(descriptor+12,50);
    st16(row,7);st16(row+2,8);st16(row+4,12);st16(row+6,40);st16(row+8,44);
    st16(row+10,33);st16(row+12,33);
    const scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    const scene_source::Matrix projection{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{1728,1824,100,1}}};
    std::memcpy(PS2_RAM+context+80,identity.data(),64);
    std::memcpy(PS2_RAM+context+144,projection.data(),64);
    std::memcpy(PS2_RAM+context+336,identity.data(),48);
    const scene_source::Vector anchor{0,0,0,1};
    std::memcpy(PS2_RAM+slot+16,anchor.data(),16);std::memcpy(PS2_RAM+context+64,anchor.data(),16);
    for(unsigned i=0;i<4;++i)st32(0xc265d0+4*i,128+i*7);
    if(kind==4)st32(0xc265dc,128);
    const bool rectangle=kind==0 || kind==2 || kind==4;
    const unsigned count=rectangle ? 2 : 4;
    for(unsigned i=0;i<count;++i) {
        const float x=(rectangle ? i : i&1) ? 96.f : 12.f;
        const float y=(rectangle ? i : i>>1) ? 80.f : 16.f;
        const unsigned u=(rectangle ? i : i&1) ? 41 : 8,v=(rectangle ? i : i>>1) ? 45 : 12;
        if(kind<2) {
            st32(data+12*i,std::bit_cast<unsigned>(x));st32(data+12*i+4,std::bit_cast<unsigned>(y));
            st32(data+12*i+8,std::bit_cast<unsigned>(2.f));
            st16(data+12*count+4*i,std::uint16_t(u*16));st16(data+12*count+4*i+2,std::uint16_t(v*16));
        } else {
            st16(data+10*i,std::uint16_t(u*16));st16(data+10*i+2,std::uint16_t(v*16));
            st16(data+10*i+4,std::uint16_t(x));st16(data+10*i+6,std::uint16_t(y));st16(data+10*i+8,2);
        }
    }
    st16(data+handle[kind],7);st8(data+handle[kind]+2,3);st8(data+handle[kind]+3,1);
    st16(data+flags[kind],1);
    for(unsigned i=0;i<8;++i)st8(data+fog[kind]+i,std::uint8_t(30+i));
    if(kind==4)st8(data+25,91);
    st32(texture,5);st32(texture+4,0x80000000u);st16(texture+16,2);st16(texture+26,9);
    st16(texture+304,1);st16(texture+306,2);st64(texture+32,0x2005800621312fc0ull);
    st32(0x58eba8,fog_callback ? callback : 0);
    Cpu c{};set32(c.r[29],stack);set32(c.r[31],returned);set32(c.r[4],context);set32(c.r[5],data);set32(c.r[16],slot);
    c.vu0.vf[0].w[3]=std::bit_cast<unsigned>(1.f);
    std::memcpy(c.vu0.vf+20,projection.data(),64);c.budget=1000000;
    calls.clear();draws.clear();tails.clear();callback_count=0;return c;
}
template<unsigned Kind> static void native(Cpu &cpu) {
    at1_qmap_atlas::render_world<Kind>(cpu,at1_qmap_atlas::world_writers[Kind].entry,0);
    if(cpu.pc==0xfeed0000u) {
        const auto continuation=cpu.r[31].w[0];yield_at=0;
        at1_qmap_atlas::render_world<Kind>(cpu,continuation,0);
    }
    check(cpu.pc==returned && cpu.r[29].w[0]==stack,"original continuation ABI");
    check(draws.size()==1,"single native publication");
    check(tails.size()==1,"single material retirement");
}
template<unsigned Kind> static void exercise() {
    constexpr bool rectangle=Kind==0 || Kind==2 || Kind==4;
    constexpr unsigned count=rectangle ? 2 : 4,frame=rectangle ? 192 : 288;
    constexpr unsigned uv=rectangle ? 64 : 96,projected=rectangle ? 96 : 160,tint=rectangle ? 128 : 224;
    at1_geometry::world_epoch.fetch_add(1);
    auto old=seed(Kind);oracle=true;retail_qmap<Kind>(old);
    check(old.pc==returned,"retail writer completion");
    const auto expected_calls=calls;
    std::array<scene_source::Vector,count> local{};
    std::array<std::array<float,2>,count> expected_uv{};
    for(unsigned i=0;i<count;++i) {
        std::memcpy(local[i].data(),PS2_RAM+stack-frame+32+16*i,16);
        for(unsigned axis=0;axis<2;++axis)expected_uv[i][axis]=float(std::int32_t(ld32(stack-frame+uv+16*i+4*axis)))/16.f;
    }
    unsigned expected_tint=0;
    for(unsigned i=0;i<4;++i)expected_tint|=(ld32(stack-frame+tint+4*i)&255)<<(8*i);
    const auto expected_fog=ld32(stack-frame+projected+12)>>4;
    auto cpu=seed(Kind);oracle=false;yield_at=0;
    const auto untouched=cpu.vu0;native<Kind>(cpu);
    check(std::memcmp(&untouched,&cpu.vu0,sizeof untouched)==0,"native geometry does no VU work");
    check(calls==expected_calls,"original ordered material and fog side effects");
    const auto first=draws.front();check(first.geometry->count==count,"source vertex count");
    check(first.image_source==scene_source::ImageSource{0xadeae0+320*7,0,0},"source image owner matches the texture-manager descriptor");
    check(first.palette_source.image==scene_source::ImageSource{0xadeae0+320*7,1,1} &&
          first.palette_source.count==256 && first.palette_source.first==0 &&
          first.palette_source.order==scene_source::PaletteSource::Order::index8,
          "Qmap material owns its completed palette bank and index layout");
    check(first.tint==expected_tint && first.fog==float(expected_fog),"source tint and fog");
    const auto &tail=tails.front();
    const auto final_uv=std::uint64_t(std::int32_t(expected_uv.back()[0]*16.f)&0x3fff)|
                       (std::uint64_t(std::int32_t(expected_uv.back()[1]*16.f)&0x3fff)<<16);
    check(first.tex0==ld64(0xadeae0+320*7+32) && tail.prim==first.prim && tail.uv==final_uv &&
          tail.rgbaq==(std::uint64_t(expected_tint)|(std::uint64_t(0x3f800000u)<<32)) &&
          !(tail.mask&(scene_source::material_fog|scene_source::material_tex0)),"TEX0 belongs to the draw, not its inherited tail");
    for(unsigned i=0;i<count;++i) {
        check(first.geometry->vertices[i].local==local[i],"retail local geometry");
        check(first.geometry->vertices[i].uv==expected_uv[i],"retail source UV");
    }
    for(unsigned point=1;point<=expected_calls.size();++point) {
        cpu=seed(Kind);yield_at=point;native<Kind>(cpu);
        check(calls==expected_calls,"yielding callbacks run once in source order");
        check(draws.front().geometry==first.geometry,"unchanged source keeps immutable mesh through callbacks");
    }
    // Fresh texture allocation: the uploader indexes the retail table by
    // a1. Exercise both clobbering predecessors with each writer's ABI.
    for(unsigned clut_count:{0u,2u}) {
        constexpr unsigned texture=0xadeae0+320*7;
        auto setup=[&] {
            auto value=seed(Kind);
            st32(texture,0xffffffffu);st16(texture+16,clut_count);
            return value;
        };
        auto retail=setup();oracle=true;retail_qmap<Kind>(retail);
        const auto upload_calls=calls;
        const auto upload=std::ranges::find(upload_calls,std::array{0x10cbd4u,display,7u,0u});
        check(upload!=upload_calls.end(),
              "retail uploader takes the texture-table handle");
        cpu=setup();oracle=false;native<Kind>(cpu);
        check(calls==upload_calls,"nonresident upload gets the source handle after fog or CLUT");
        cpu=setup();yield_at=unsigned(upload-upload_calls.begin()+1);native<Kind>(cpu);
        check(calls==upload_calls,"resuming the uploader does not submit it twice");
    }
    // Camera, instance color and lighting changes cannot rebuild geometry.
    cpu=seed(Kind);st32(context+80+48,std::bit_cast<unsigned>(6.f));
    st32(0xc265d0,77);native<Kind>(cpu);
    check(draws.front().geometry==first.geometry,"camera/tint update preserves mesh");
    check(draws.front().image_source==first.image_source,"camera/tint update preserves source image owner");
    check(draws.front().tint!=first.tint,"instance tint dirty update");
    cpu=seed(Kind);st64(0xadeae0+320*7+32,*first.tex0^0x155u);native<Kind>(cpu);
    check(draws.front().image_source==first.image_source && draws.front().tex0!=first.tex0,
          "texture relocation keeps the authored image owner");
    constexpr unsigned texture=0xadeae0+320*7;
    cpu=seed(Kind);
    const auto linear_tex0=(*first.tex0&~((63ull<<20)|(15ull<<51)|(31ull<<56)))|
        (0x14ull<<20)|(2ull<<51)|(1ull<<55)|(3ull<<56);
    st64(texture+32,linear_tex0);st16(texture+16,8);st16(texture+304,4);native<Kind>(cpu);
    const auto selected=draws.front().palette_source;
    check(selected.image==scene_source::ImageSource{texture,1,4} && selected.count==16 && selected.first==48 &&
          selected.row==3 && !selected.column && selected.order==scene_source::PaletteSource::Order::linear,
          "Qmap carries its authored CSM2 row and newly committed bank");
    st16(texture+306,7);st32(0xc26534,6);
    check(selected.image.bank==4 && selected.row==3 && first.palette_source.image.bank==1,
          "retained Qmap palette selection does not consult the next source latch");
    check(first.atlas_cell==std::array{8,12,40,44},"type-50 material owns its atlas cell");
    cpu=seed(Kind);st32(descriptor+12,51);native<Kind>(cpu);
    check(draws.front().geometry==first.geometry && !draws.front().atlas_cell,
          "type-51 material can share the mesh without inheriting the prior cell");
    cpu=seed(Kind);st16(row+2,9);st16(row+10,32);native<Kind>(cpu);
    check(draws.front().geometry==first.geometry && !draws.front().atlas_cell,
          "descriptor-only cell changes cannot clamp mismatched source UVs");
    cpu=seed(Kind);st16(row+2,9);st16(row+10,32);
    for(unsigned i=0;i<count;++i) {
        if(rectangle ? i==0 : (i&1)==0)
            st16(data+(Kind<2 ? 12*count+4*i : 10*i),9*16);
    }
    native<Kind>(cpu);
    check(draws.front().geometry!=first.geometry && draws.front().atlas_cell==std::array{9,12,40,44},
          "matching authored UV revision certifies new cell");
    check(first.atlas_cell==std::array{8,12,40,44},"retained draw keeps its original cell");
    // A real source mutation publishes a new immutable revision while old
    // queued frames retain their original vertex values.
    cpu=seed(Kind);
    if constexpr(Kind<2)st32(data,std::bit_cast<unsigned>(14.f));else st16(data+4,14);
    native<Kind>(cpu);const auto changed=draws.front();
    check(changed.geometry!=first.geometry && changed.geometry->revision!=first.geometry->revision,"real geometry mutation");
    check(first.geometry->vertices[0].local[0]==12.f,"old source lease is immutable");
    const auto life=changed.lifetime;
    st32(data-4,136u|1u);at1_geometry::world_allocation_freed(data,std::span<const std::uint8_t>(PS2_RAM,kRamSize));
    cpu=seed(Kind);native<Kind>(cpu);check(draws.front().lifetime!=life,"allocation reuse owns a new lifetime");
}
int main(int argc,char **argv) {try {
    check(argc==2,"retail ELF argument");std::ifstream file(argv[1],std::ios::binary);
    file.seekg(0x1000);file.read(reinterpret_cast<char *>(PS2_RAM+0x100000),9938616);check(bool(file),"retail constants");
    at1_geometry::world_submit.store(submitted);
    at1_geometry::world_material.store(material_retired);
    exercise<0>();exercise<1>();exercise<2>();exercise<3>();exercise<4>();
    std::puts("persistent Qmap: all five source formats, original callbacks, yields, camera reuse, dirty geometry and allocation lifetimes passed");
    return 0;
} catch(const std::exception &e) {std::fprintf(stderr,"%s\n",e.what());return 1;}}
