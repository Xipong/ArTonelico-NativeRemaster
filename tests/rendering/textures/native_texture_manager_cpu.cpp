#include "at1_texture_manager.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <fstream>
#include <string>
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
void bad_entry(Cpu&,unsigned){std::abort();}
void breakpoint(Cpu&,unsigned){std::abort();}
}
using namespace ps2;
namespace {
constexpr unsigned display=0x1800000,packet=0x1810000,pixels=0x1820000,palettes=0x1830000,stack=0x1f00000;
constexpr unsigned returned=0x12345678,paused=0x87654321;
unsigned texture=7,allocated_block=0x2000,palette_block=0x2807;
bool yielding{},native_execution{};
unsigned graphics_calls{};
struct Image {
    at1_tim2_transfer::SourceIdentity source;
    unsigned width,height,format,block,pitch;
    std::vector<std::uint8_t> pixels;
    bool operator==(const Image &) const = default;
};
std::vector<Image> images;
enum class Event {load,allocate,flush,publish,residency,retire};
std::vector<Event> events;
std::vector<std::uint64_t> retired;
void callee(Cpu&,unsigned,unsigned,unsigned);
void retail_residency(Cpu&,unsigned,unsigned);
bool publish(Cpu&,unsigned owner,const at1_tim2_transfer::Upload &value) {
    assert(value.valid() && owner==display && !ld32(display+48));
    images.push_back({value.source,value.width,value.height,value.format,value.block,value.pitch,
        {value.pixels.begin(),value.pixels.end()}});
    events.push_back(Event::publish);return true;
}
void retire(Cpu&,std::uint64_t object) {retired.push_back(object);events.push_back(Event::retire);}
}
namespace ps2 {
void dispatch(Cpu &c,unsigned,unsigned depth){assert(c.pc==0x10694c);callee(c,1,259,depth);}
void call(Cpu&,unsigned,unsigned){std::abort();}
}
namespace {
#include "texture_manager_oracle.inc"
void callee(Cpu &c,unsigned unit,unsigned entry,unsigned depth) {
    const auto descriptor=at1_texture_manager::descriptors+320*texture;
    if(unit==3 && entry==61) {
        events.push_back(Event::residency);retail_residency(c,0x10c808,depth);return;
    }
    if(unit==3 && entry==86) {events.push_back(Event::load);st16(c.r[4].w[0]+82,1);}
    else if(unit==3 && entry==120) {
        events.push_back(Event::allocate);st32(c.r[4].w[0],allocated_block);set32(c.r[2],allocated_block);
    } else if(unit==0 && entry==156) {events.push_back(Event::allocate);set32(c.r[2],palette_block);}
    else if(unit==1 && entry==259) {
        events.push_back(Event::flush);st32(display,packet);st32(display+48,0);
        if(std::exchange(yielding,false)) {c.pc=paused;return;}
    } else if(unit==3 && entry==199) {
        assert(!native_execution);++graphics_calls;st32(display+48,ld32(display+48)+2);st32(display,ld32(display)+32);
    } else if((unit==0x8f && (entry==253 || entry==132)) || (unit==0x90 && entry==314)) {
        assert(!native_execution);++graphics_calls;set32(c.r[2],0);
    } else if(unit==0x8f && entry==158) {
        assert(!native_execution);++graphics_calls;
        const auto buf=ld64(c.r[4].w[0]+16),rect=ld64(c.r[4].w[0]+48);
        const auto width=unsigned(rect&0xfff),height=unsigned((rect>>32)&0xfff),format=unsigned(buf>>56);
        const bool palette=c.r[4].w[0]==descriptor+208;
        const auto count=(std::uint64_t(width)*height*at1_tim2_transfer::transfer_bits(format)+7)/8;
        images.push_back({{descriptor,unsigned(palette),palette ? unsigned(ld16(descriptor+304)) : 0u},
            width,height,format,unsigned(buf>>32)&0x3fff,unsigned(buf>>48)&0x3f,
            {PS2_RAM+c.r[5].w[0],PS2_RAM+c.r[5].w[0]+count}});
        images.back().pitch*=64;events.push_back(Event::publish);set32(c.r[2],0);
    } else if(unit==3 && entry==65) {st32(descriptor,~0u);st32(descriptor+4,~0u);}
    else if(unit==0 && entry==73) {set32(c.r[2],0);}
    else if(unit==0xb5 && entry==250) {set32(c.r[2],0);}
    else if(unit==0xb5 && entry==158) {std::memset(PS2_RAM+c.r[4].w[0],c.r[5].w[0],c.r[6].w[0]);}
    else std::abort();
    c.pc=c.r[31].w[0];
}
struct Case {unsigned format,width,height,palette_format,palette_count,bank;bool csm2;};
Cpu seed(const Case &test,bool palette,bool pending,bool unloaded=false) {
    const auto d=at1_texture_manager::descriptors+320*texture;
    std::fill(PS2_RAM+d,PS2_RAM+d+320,0);
    st32(d,allocated_block);st32(d+4,palette_block);st16(d+8,test.format);st16(d+10,test.palette_format);
    st16(d+14,(test.width+63)/64);st16(d+16,test.palette_count);st16(d+22,test.width);st16(d+24,test.height);
    st16(d+26,32);st16(d+28,4);st16(d+80,1);st16(d+82,!unloaded);st16(d+304,test.bank);st16(d+306,0xffff);
    st64(d+32,0x200000040000c000ull|(std::uint64_t(test.csm2)<<55));
    st32(d+96,pixels);st32(d+100,palettes);
    for(unsigned i=0;i<16384;++i) {PS2_RAM[pixels+i]=std::uint8_t(i*17+texture);PS2_RAM[palettes+i]=std::uint8_t(i*29+texture);}
    const auto build=[&](bool clut) {
        Cpu c{};set32(c.r[29],stack-1024);set32(c.r[31],returned);c.budget=100000;
        set32(c.r[4],d+(clut ? 208 : 112));set32(c.r[5],clut ? palette_block : allocated_block);
        set32(c.r[6],clut ? 1 : (test.width+63)/64);set32(c.r[7],clut ? test.palette_format : test.format);
        const bool eight=test.format==0x13 || test.format==0x1b;
        set32(c.r[10],clut ? (test.csm2 ? 16 : eight ? 16 : 8) : test.width);
        set32(c.r[11],clut ? (test.csm2 ? test.palette_count : eight ? 16 : 2) : test.height);
        retail_setup(c,0x33e018);assert(c.pc==returned);
    };
    build(false);build(true);
    st32(display,packet+(pending ? 16 : 0));st32(display+4,packet);st32(display+48,pending);
    st32(0xa7a748,0x2800);st32(0xa7a738,0); // palette pool base and image residency threshold
    std::fill(PS2_RAM+0xc25520,PS2_RAM+0xc26120,0xff);
    Cpu cpu{};
    for(unsigned i=1;i<32;++i)cpu.r[i].d[0]=0x1234000000000000ull+i;
    set32(cpu.r[29],stack);set32(cpu.r[31],returned);set32(cpu.r[4],display);set32(cpu.r[5],texture);
    cpu.budget=1000000;
    images.clear();events.clear();retired.clear();graphics_calls=0;
    (void)palette;return cpu;
}
void run(Cpu &cpu,bool palette,bool native,bool pause) {
    native_execution=native;yielding=pause;
    const auto owner=native ? native_manager : retail_manager;
    owner(cpu,palette ? 0x10cd80 : 0x10cbd4,0);
    if(cpu.pc==paused) {assert(images.empty());owner(cpu,cpu.r[31].w[0],0);}
    assert(cpu.pc==returned && cpu.r[29].w[0]==stack && cpu.r[2].w[0]==1);
}
void exercise(const Case &test,bool palette,bool pending,bool pause,bool unloaded) {
    const auto d=at1_texture_manager::descriptors+320*texture;
    auto old=seed(test,palette,pending,unloaded);run(old,palette,false,pause);
    const auto expected=images;
    const auto expected_events=events;
    assert(graphics_calls==5 && expected.size()==1);
    std::array<std::uint8_t,320> descriptor;std::memcpy(descriptor.data(),PS2_RAM+d,320);
    std::array<std::uint8_t,3072> residency;std::memcpy(residency.data(),PS2_RAM+0xc25520,residency.size());
    auto next=seed(test,palette,pending,unloaded);
    const auto transfer_word=ld64(d+(palette ? 224 : 128));
    run(next,palette,true,pause);
    assert(graphics_calls==0 && images==expected && events==expected_events);
    assert(!std::memcmp(residency.data(),PS2_RAM+0xc25520,residency.size()));
    // The old generated BITBLT payload is not updated by the native author.
    // Every remaining descriptor field and callee-saved register is identical.
    const unsigned transfer=palette ? 224 : 128;
    assert(ld64(d+transfer)==transfer_word);
    std::memcpy(descriptor.data()+transfer,&transfer_word,8);
    assert(!std::memcmp(descriptor.data(),PS2_RAM+d,descriptor.size()));
    for(unsigned i=16;i<=23;++i)assert(next.r[i].d[0]==old.r[i].d[0]);
    const auto retained=images.front();
    PS2_RAM[palette ? palettes : pixels]^=0xff;
    assert(images.front()==retained);
}
void lifetimes() {
    const Case test{0x13,64,16,0,1,0,false};
    const auto d=at1_texture_manager::descriptors+320*texture;
    for(unsigned which=0;which<3;++which) {
        const unsigned pc=which==0 ? 0x10a7c8 : which==1 ? 0x10d0b0 : 0x10c5d8;
        const auto old=which==0 ? retail_reinitialize : which==1 ? retail_release : retail_reset;
        const auto next=which==0 ? native_reinitialize : which==1 ? native_release : native_reset;
        auto cpu=seed(test,false,false);set32(cpu.r[4],which==0 ? d : texture);old(cpu,pc,0);
        std::vector<std::uint8_t> expected(PS2_RAM+at1_texture_manager::descriptors,
            PS2_RAM+at1_texture_manager::descriptors+320*4181);
        const auto result=cpu;
        cpu=seed(test,false,false);set32(cpu.r[4],which==0 ? d : texture);next(cpu,pc,0);
        assert(retired==(which==2 ? std::vector<std::uint64_t>{at1_glyph_cache::object,0} :
            std::vector<std::uint64_t>{d}));
        assert(!std::memcmp(expected.data(),PS2_RAM+at1_texture_manager::descriptors,expected.size()));
        assert(cpu.pc==result.pc && cpu.r[29].d[0]==result.r[29].d[0]);
    }
}
}
int main(int argc,char **argv) {
    assert(argc==2);std::ifstream elf(argv[1],std::ios::binary);
    elf.seekg(0x1000);elf.read(reinterpret_cast<char*>(PS2_RAM+0x100000),9938616);assert(elf);
    at1_tim2_transfer::submit.store(publish);at1_tim2_transfer::retire.store(retire);
    const std::array cases{
        Case{0,32,8,0,1,0,false},Case{1,16,7,0,1,0,false},Case{2,32,8,0,1,0,false},
        Case{0x13,64,16,0,4,2,false},Case{0x1b,32,16,2,1,0,false},
        Case{0x14,32,16,0,4,3,false},Case{0x24,64,16,2,1,0,false},
        Case{0x2c,64,16,2,4,0,true},Case{0x13,64,16,2,8,0,true}};
    for(const auto &test:cases)for(bool pending:{false,true})for(bool pause:{false,true})
        for(bool unloaded:{false,true}) {
            texture=texture==7 ? 63 : texture==63 ? 785 : 7;
            exercise(test,false,pending,pause,unloaded);
            if(test.format>=0x13)exercise(test,true,pending,pause,unloaded);
        }
    lifetimes();
    auto invalid=seed({1,17,7,0,1,0,false},false,false);
    bool refused=false;
    try {run(invalid,false,true,false);}catch(const std::runtime_error&){refused=true;}
    assert(refused && images.empty());
    std::puts("source texture manager: exact retail payload/residency, yielding flush, callee ABI, selected banks and lifetime retirement passed");
}
