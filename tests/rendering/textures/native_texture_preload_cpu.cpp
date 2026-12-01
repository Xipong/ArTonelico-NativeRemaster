#include "at1_texture_manager.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>
#include "preload_binding.inc"

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};unsigned g_watch_base{},g_watch_end{};
bool preempt(Cpu&){return false;}
void watch_hit(unsigned,unsigned,const char*){std::abort();}
#define LOAD(N,T) T slow_ld##N(unsigned){std::abort();}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(unsigned,T){std::abort();}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(unsigned,Reg128&){std::abort();}
void slow_st128(unsigned,const Reg128&){std::abort();}
void bad_entry(Cpu&,unsigned){std::abort();}
void breakpoint(Cpu&,unsigned){std::abort();}
void dispatch(Cpu&,unsigned,unsigned){std::abort();}
void call(Cpu&,unsigned,unsigned){std::abort();}
}
using namespace ps2;
namespace {
constexpr unsigned texture=785,descriptor=0xadeae0+320*texture;
constexpr unsigned pixels=0x1820000,palettes=0x1830000,stack=0x1f00000;
constexpr unsigned returned=0x12345678,paused=0x87654321;
constexpr unsigned image_block=0x2000,palette_block=0x2807;
struct Image {
    at1_tim2_transfer::SourceIdentity source;
    unsigned width,height,format;
    std::vector<std::uint8_t> pixels;
    bool operator==(const Image&)const=default;
};
std::vector<Image> images;
std::vector<std::string> events;
unsigned graphics_calls{},image_attempts{},pause_call{},calls{};
bool native_execution{},palette_retry{},image_retry{},image_failed{};
bool accept=true;
void callee(Cpu&,unsigned,unsigned,unsigned);
void retail_residency(Cpu&,unsigned,unsigned);
bool publish(Cpu&,unsigned display,const at1_tim2_transfer::Upload &value) {
    assert(!display && value.valid());
    if(!accept)return false;
    images.push_back({value.source,value.width,value.height,value.format,
        {value.pixels.begin(),value.pixels.end()}});
    events.push_back(value.source.part ? "palette" : "image");return true;
}
#include "texture_preload_oracle.inc"

void callee(Cpu &c,unsigned unit,unsigned entry,unsigned depth) {
    bool can_pause=true;
    if(unit==0 && entry==156) {
        assert(!native_execution);
        events.push_back("palette allocate");set32(c.r[2],palette_retry ? ~0u : palette_block);
    } else if(unit==3 && entry==186) {
        assert(!native_execution);
        events.push_back("palette reclaim");set32(c.r[2],palette_block);
    } else if(unit==3 && entry==120) {
        assert(!native_execution);
        events.push_back("image allocate");
        const auto block=(image_failed || (image_retry && !image_attempts++)) ? ~0u : image_block;
        st32(descriptor,block);set32(c.r[2],block);
    } else if(unit==3 && entry==177) {
        assert(!native_execution);
        events.push_back("image reclaim");
    } else if(unit==3 && entry==61) {
        assert(!native_execution);
        events.push_back("residency");retail_residency(c,0x10c808,depth);
    } else if(unit==0x8f && entry==149) {
        assert(!native_execution);++graphics_calls;can_pause=false;
        retail_setup(c,0x33e018,depth);
    } else if(unit==0x8f && entry==158) {
        assert(!native_execution);++graphics_calls;can_pause=false;
        const auto header=c.r[4].w[0];
        const auto buf=ld64(header+16),rect=ld64(header+48);
        const auto width=unsigned(rect&0xfff),height=unsigned((rect>>32)&0xfff),format=unsigned(buf>>56);
        const auto count=std::size_t(ld64(header+80)&0x7fff)*16;
        const bool palette=header==descriptor+208;
        images.push_back({{descriptor,unsigned(palette),0},width,height,format,
            {PS2_RAM+c.r[5].w[0],PS2_RAM+c.r[5].w[0]+count}});
        events.push_back(palette ? "palette" : "image");set32(c.r[2],0);
    } else if((unit==3 && entry==72) || (unit==0x90 && entry==314) ||
              (unit==0x8f && entry==132)) {
        assert(!native_execution);++graphics_calls;can_pause=false;set32(c.r[2],0);
    } else std::abort();
    c.pc=can_pause && ++calls==pause_call ? paused : c.r[31].w[0];
}
struct Case {unsigned format,width,height,palette_format,count;bool linear;};
Cpu seed(const Case &test,unsigned flags,bool resident) {
    at1_tim2_transfer::invalidate(0);
    std::fill(PS2_RAM+descriptor,PS2_RAM+descriptor+320,0);
    st32(descriptor,resident ? image_block : ~0u);st32(descriptor+4,resident ? palette_block : ~0u);
    st16(descriptor+8,test.format);st16(descriptor+10,test.palette_format);
    st16(descriptor+14,(test.width+63)/64);st16(descriptor+16,test.count);
    st16(descriptor+22,test.width);st16(descriptor+24,test.height);
    st16(descriptor+26,32);st16(descriptor+28,4);st16(descriptor+80,1);st16(descriptor+82,1);
    // Preload always publishes the base palette, even with a different later request.
    st16(descriptor+304,3);st16(descriptor+306,2);
    st64(descriptor+32,0x200000040000c000ull|(std::uint64_t(test.linear)<<55));
    st32(descriptor+96,pixels);st32(descriptor+100,palettes);
    for(unsigned i=0;i<16384;++i) {
        PS2_RAM[pixels+i]=std::uint8_t(i*17+texture);PS2_RAM[palettes+i]=std::uint8_t(i*29+texture);
    }
    const auto setup=[&](bool clut) {
        Cpu c{};set32(c.r[29],stack-1024);set32(c.r[31],returned);c.budget=100000;
        set32(c.r[4],descriptor+(clut ? 208 : 112));set32(c.r[5],0);
        set32(c.r[6],clut ? 1 : (test.width+63)/64);set32(c.r[7],clut ? test.palette_format : test.format);
        const bool eight=test.format==0x13 || test.format==0x1b;
        set32(c.r[10],clut ? (test.linear ? 16 : eight ? 16 : 8) : test.width);
        set32(c.r[11],clut ? (test.linear ? test.count : eight ? 16 : 2) : test.height);
        retail_setup(c,0x33e018);assert(c.pc==returned);
    };
    setup(false);setup(true);
    st32(0xa7a748,0x2800);st32(0xa7a738,0);
    std::fill(PS2_RAM+0xc25520,PS2_RAM+0xc26120,0xff);
    Cpu c{};for(unsigned i=1;i<32;++i)c.r[i].d[0]=0x1234000000000000ull+i;
    set32(c.r[29],stack);set32(c.r[31],returned);set32(c.r[4],texture);set32(c.r[5],flags);
    c.budget=1000000;images.clear();events={"prior display"};graphics_calls=image_attempts=calls=0;
    if(resident) {
        assert(at1_tim2_transfer::publish(c,0,at1_texture_manager::image(descriptor,false,0)));
        if(test.count)assert(at1_tim2_transfer::publish(c,0,at1_texture_manager::image(descriptor,true,0)));
        images.clear();events={"prior display"};
    }
    return c;
}
void run(Cpu &c,bool native) {
    native_execution=native;
    const auto owner=native ? native_preload : retail_preload;
    owner(c,0x10a534,0);
    while(c.pc==paused)owner(c,c.r[31].w[0],0);
    assert(c.pc==returned && c.r[29].w[0]==stack);
    events.push_back("later display");
}
void exercise(const Case &test,unsigned flags,bool resident,unsigned pause=0) {
    pause_call=pause;
    auto old=seed(test,flags,resident);run(old,false);
    const auto expected=images;
    auto expected_events=events;
    std::erase_if(expected_events,[](const auto &event){return event=="residency" || event.ends_with(" allocate") || event.ends_with(" reclaim");});
    std::array<std::uint8_t,320> desc;std::memcpy(desc.data(),PS2_RAM+descriptor,desc.size());
    auto next=seed(test,flags,resident);
    std::array<std::uint8_t,3072> residency;std::memcpy(residency.data(),PS2_RAM+0xc25520,residency.size());
    // Native source identity and publication completely replace placement.
    // Poisoned former slots must not influence payloads or be rewritten.
    st32(descriptor,0xdeadbeef);st32(descriptor+4,0x5badcafe);
    std::memcpy(desc.data(),PS2_RAM+descriptor,8);
    std::memcpy(desc.data()+128,PS2_RAM+descriptor+128,8);
    std::memcpy(desc.data()+224,PS2_RAM+descriptor+224,8);
    run(next,true);
    assert(!graphics_calls && images==expected && events==expected_events);
    // The source policy retains material values and has no physical addresses.
    auto expected_policy=std::uint64_t{};std::memcpy(&expected_policy,desc.data()+32,8);
    if(resident) {
        if(!(flags&1u))expected_policy=(expected_policy&~(63ull<<20))|(std::uint64_t(test.format)<<20);
        if(!(flags&2u) && test.count)expected_policy=(expected_policy&~(15ull<<51))|(std::uint64_t(test.palette_format)<<51);
    }
    if((!(flags&1u)) || (!(flags&2u) && test.count))expected_policy&=scene_source::material_texture_fields;
    std::memcpy(desc.data()+32,&expected_policy,8);
    assert(!std::memcmp(desc.data(),PS2_RAM+descriptor,desc.size()));
    assert(!std::memcmp(residency.data(),PS2_RAM+0xc25520,residency.size()));
    for(unsigned i=16;i<=23;++i)assert(next.r[i].d[0]==old.r[i].d[0]);
    const auto retained=images;PS2_RAM[pixels]^=0xff;PS2_RAM[palettes]^=0xff;assert(images==retained);
}
void guards() {
    const Case test{0x13,64,16,0,1,false};
    exercise(test,0,false); // warm the actual source proof before a watched code write
    auto c=seed(test,0,false);
    const auto byte=ld8(0x10a5a0);st8(0x10a5a0,byte^1);
    bool refused=false;
    try {run(c,true);}catch(const std::runtime_error&){refused=true;}
    assert(refused && images.empty());st8(0x10a5a0,byte);
    exercise(test,0,false);
    source_memory_revision::replace_ram(PS2_RAM);
    PS2_RAM[0x10a5a0]^=1; // a replacement RAM image also revokes the prior proof
    c=seed(test,0,false);refused=false;
    try {run(c,true);}catch(const std::runtime_error&){refused=true;}
    assert(refused && images.empty());st8(0x10a5a0,byte);
    c=seed(test,0,false);st16(descriptor+82,0);refused=false;
    try {run(c,true);}catch(const std::runtime_error&){refused=true;}
    assert(refused && images.empty());
    c=seed({1,17,7,0,0,false},0,false);refused=false;
    try {run(c,true);}catch(const std::runtime_error&){refused=true;}
    assert(refused && images.empty());
}
void normalization() {
    for(unsigned format:{0x13u,0x14u,0x2cu})for(unsigned count:{2u,4u,8u,32u})
        for(bool resident:{false,true})for(bool linear:{false,true}) {
            const Case test{format,32,16,2,count,linear};
            auto old=seed(test,0,true);set32(old.r[4],descriptor);native_execution=false;
            retail_normalize(old,0x10a720);
            const auto expected=images;
            std::array<std::uint8_t,320> desc;std::memcpy(desc.data(),PS2_RAM+descriptor,desc.size());
            auto next=seed(test,0,resident);set32(next.r[4],descriptor);native_execution=true;
            std::memcpy(desc.data(),PS2_RAM+descriptor,8);
            std::memcpy(desc.data()+208,PS2_RAM+descriptor+208,96); // retired SDK setup packet
            native_normalize(next,0x10a720);
            assert(!graphics_calls && images==expected && next.r[2].d[0]==old.r[2].d[0]);
            assert(!std::memcmp(desc.data(),PS2_RAM+descriptor,desc.size()));
            assert(next.pc==returned && next.r[29].w[0]==stack);
            for(unsigned i=16;i<=23;++i)assert(next.r[i].d[0]==old.r[i].d[0]);
            assert(bool(ld64(descriptor+32)&(1ull<<55)));
            assert(images.size()==1 && images[0].width==16 && images[0].height==count);
        }
    auto c=seed({0x13,32,16,2,4,false},0,true);set32(c.r[4],descriptor);
    const auto byte=ld8(0x10a720);st8(0x10a720,byte^1);
    bool refused=false;
    try {native_normalize(c,0x10a720);}catch(const std::runtime_error&){refused=true;}
    assert(refused && images.empty());st8(0x10a720,byte);
}
}
int main(int argc,char **argv) {
    assert(argc==3);std::ifstream elf(argv[1],std::ios::binary);
    elf.seekg(0x1000);elf.read(reinterpret_cast<char*>(PS2_RAM+0x100000),9938616);assert(elf);
    source_memory_revision::replace_ram(PS2_RAM);at1_tim2_transfer::submit.store(publish);
    const std::string mode=argv[2];
    const Case indexed{0x13,64,16,0,4,false};
    if(mode=="payloads")for(const auto &test:std::array{
        Case{0,32,8,0,0,false},Case{1,16,8,0,0,false},Case{2,32,8,0,0,false},
        indexed,Case{0x1b,32,16,2,1,false},Case{0x14,32,16,0,4,false},
        Case{0x24,64,16,2,1,false},Case{0x2c,64,16,2,4,true},Case{0x13,64,16,2,8,true}})
        exercise(test,0,false);
    else if(mode=="readiness")for(unsigned flags=0;flags<4;++flags)for(bool resident:{false,true})
        exercise(indexed,flags,resident);
    else if(mode=="order")for(unsigned pause=1;pause<=8;++pause) {
        palette_retry=image_retry=true;exercise(indexed,0,false,pause);
    } else if(mode=="guards")guards();
    else if(mode=="normalize")normalization();
    else std::abort();
    std::printf("PASS %s: native preload owns exact source pixels and publication order without placement\n",argv[2]);
}
