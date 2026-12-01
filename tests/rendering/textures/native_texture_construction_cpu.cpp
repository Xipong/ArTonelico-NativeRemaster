#include "at1_texture_construction_source.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {
using namespace ps2;
constexpr unsigned descriptor=0xadeae0+320*12,pixels=0x1800000,heap=0x1840000,stack=0x1f00000;
constexpr unsigned returned=0x12345678,paused=0x87654321,converter=0x123444;
constexpr unsigned dead_image=0xdeadbeef,dead_palette=0xbadc0ffe;
struct Image {
    at1_tim2_transfer::SourceIdentity source;
    unsigned width,height,format;
    std::vector<std::uint8_t> pixels;
    bool operator==(const Image&)const=default;
};
struct Call {unsigned pc,a,b,n;bool operator==(const Call&)const=default;};
std::vector<Image> images;
std::vector<Call> calls;
unsigned next_alloc{},pause_call{},call_count{},graphics_calls{},case_entry{};
bool native_mode{},resident{},accept=true;
void check(bool value,const char *why) {if(!value)throw std::runtime_error(why);}
bool publish(Cpu&,unsigned display,const at1_tim2_transfer::Upload &value) {
    check(!display && value.valid(),"constructor published invalid image");
    if(!accept)return false;
    images.push_back({value.source,value.width,value.height,value.format,{value.pixels.begin(),value.pixels.end()}});
    return true;
}
void callee(Cpu&,unsigned,unsigned,unsigned);
}
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};unsigned g_watch_base{},g_watch_end{};
void watch_hit(unsigned,unsigned,const char*) {throw std::runtime_error("constructor wrote retired envelope");}
std::uint64_t slow_ld64(unsigned) {throw std::runtime_error("unexpected texture MMIO read");}
std::uint32_t slow_ld32(unsigned a) {return slow_ld64(a);}
std::uint16_t slow_ld16(unsigned a) {return slow_ld64(a);}
std::uint8_t slow_ld8(unsigned a) {return slow_ld64(a);}
void slow_st64(unsigned,std::uint64_t) {throw std::runtime_error("constructor attempted raw graphics transfer");}
void slow_st32(unsigned a,std::uint32_t v) {slow_st64(a,v);}
void slow_st16(unsigned a,std::uint16_t v) {slow_st64(a,v);}
void slow_st8(unsigned a,std::uint8_t v) {slow_st64(a,v);}
void slow_ld128(unsigned,Reg128&) {throw std::runtime_error("unexpected source FIFO read");}
void slow_st128(unsigned,const Reg128&) {throw std::runtime_error("source attempted raw FIFO write");}
bool preempt(Cpu&) {return false;}
void breakpoint(Cpu&,unsigned) {throw std::runtime_error("source texture breakpoint");}
void dispatch(Cpu&,unsigned,unsigned) {throw std::runtime_error("unexpected texture source dispatch");}
void call(Cpu &c,unsigned target,unsigned) {
    check(target==converter,"unexpected source color converter");
    calls.push_back({target,c.r[4].w[0],c.r[5].w[0],0});
    for(unsigned i=0;i<c.r[5].w[0];++i)st32(c.r[4].w[0]+4*i,ld32(c.r[4].w[0]+4*i)^0x00a55a33);
    c.pc=++call_count==pause_call?paused:c.r[31].w[0];
}
}
namespace {
#include "texture_construction_oracle.inc"
void callee(Cpu &c,unsigned unit,unsigned entry,unsigned depth) {
    unsigned pc{};bool can_pause=true;
    if(unit==2) {
        pc=source_pc(entry);
        if(pc>=0x109798 && pc<0x1098a4)reorder(c,pc,depth);
        else if(pc>=0x1098a4 && pc<0x10998c)repack32(c,pc,depth);
        else if(pc>=0x10998c && pc<0x109a8c)convert16(c,pc,depth);
        else if(pc>=0x109f70 && pc<0x10a064)dimensions(c,pc,depth);
        else if(pc>=0x10ab24 && pc<0x10abd8)expand16(c,pc,depth);
        else if(pc>=0x10ad84 && pc<0x10ae48)luminance(c,pc,depth);
        else if(pc>=0x10b178 && pc<0x10b1e8)palette_copy(c,pc,depth);
        else (native_mode?native:raw)(c,pc,depth);
        return;
    } else if(unit==0 && entry==69) {
        pc=0x100388;calls.push_back({pc,c.r[4].w[0],c.r[5].w[0],0});
        check(c.r[4].w[0]==16 && c.r[5].w[0]<0x10000,"invalid source allocation");
        set32(c.r[2],next_alloc);next_alloc+=(c.r[5].w[0]+15u)&~15u;
    } else if(unit==0 && entry==73) {
        pc=0x1003c0;calls.push_back({pc,c.r[4].w[0],0,0});
    } else if(unit==0 && entry==156) {
        check(!native_mode,"native constructor allocated video memory");
        pc=0x101414;can_pause=false;set32(c.r[2],0x2800);
    } else if(unit==0 && entry==115) {
        check(!native_mode,"native constructor freed video memory");
        pc=0x100adc;can_pause=false;set32(c.r[2],0);
    } else if(unit==3 && entry==120) {
        check(!native_mode,"native constructor entered video-memory placement");
        pc=0x10cf40;can_pause=false;
        st32(c.r[4].w[0],resident?0x2000u:~0u);set32(c.r[2],resident?0x2000u:~0u);
    } else if(unit==0xb5 && entry==154) {
        pc=0x3d5acc;calls.push_back({pc,c.r[4].w[0],c.r[5].w[0],c.r[6].w[0]});
        std::memmove(PS2_RAM+ram_address::offset(c.r[4].w[0]),PS2_RAM+ram_address::offset(c.r[5].w[0]),c.r[6].w[0]);
        set32(c.r[2],c.r[4].w[0]);
    } else if(unit==0x8f && entry==149) {
        check(!native_mode,"native constructor retained SDK envelope");++graphics_calls;
        setup(c,0x33e018,depth);return;
    } else if(unit==0x8f && entry==158) {
        check(!native_mode,"native constructor retained SDK upload");++graphics_calls;can_pause=false;
        const auto header=c.r[4].w[0],payload=ram_address::offset(c.r[5].w[0]);
        const auto buf=ld64(header+16),rect=ld64(header+48);
        const unsigned width=rect&0xfff,height=rect>>32&0xfff,format=buf>>56;
        const auto bytes=std::size_t(ld64(header+80)&0x7fff)*16;
        const bool palette=header==descriptor+208;
        if(palette) {
            const auto one_height=width==16?16u:2u;
            check(height%one_height==0,"oracle palette image shape");
            const auto banks=height/one_height;
            const auto count=bytes/banks;
            for(unsigned bank=0;bank<banks;++bank)images.push_back({{descriptor,1,bank},width,one_height,format,
                {PS2_RAM+payload+bank*count,PS2_RAM+payload+(bank+1)*count}});
        } else images.push_back({{descriptor,0,0},width,height,format,{PS2_RAM+payload,PS2_RAM+payload+bytes}});
        set32(c.r[2],0);
    } else if((unit==3 && entry==72) || (unit==0x90 && entry==314) || (unit==0x8f && entry==132)) {
        check(!native_mode,"native constructor retained graphics synchronization");
        ++graphics_calls;can_pause=false;set32(c.r[2],0);
    } else throw std::runtime_error("unexpected texture source dependency");
    c.pc=can_pause && ++call_count==pause_call?paused:c.r[31].w[0];
}
struct Case {unsigned entry,format,width,height,banks;bool color,loaded;};
Cpu seed(const Case &test,bool native_execution,unsigned pause=0) {
    g_watch_on=false;images.clear();calls.clear();graphics_calls=call_count=0;pause_call=pause;
    next_alloc=heap;native_mode=native_execution;resident=test.loaded;accept=true;case_entry=test.entry;
    at1_tim2_transfer::invalidate(descriptor);
    std::memset(PS2_RAM+descriptor,0,320);std::memset(PS2_RAM+descriptor+112,0xa5,192);
    std::memset(PS2_RAM+heap,0x92,0x20000);
    for(unsigned i=0;i<0x20000;++i)PS2_RAM[pixels+i]=std::uint8_t(i*37+i/17);
    st32(descriptor,~0u);st32(descriptor+4,0x2800);st16(descriptor+8,test.format);
    st16(descriptor+10,(test.entry==0x109d88 || test.entry==0x109e94)?test.height:2);
    st64(descriptor+32,0xffffffffffffffffull);st16(descriptor+82,0);
    st32(0x58eba8,test.color?converter:0);at1_tim2_transfer::submit.store(publish);
    Cpu c{};for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x1234000000000000ull+i;c.r[i].d[1]=0x5678000000000000ull+i;}
    c.r[4].d[0]=pixels;c.r[5].d[0]=descriptor;c.r[6].d[0]=test.width;
    c.r[7].d[0]=test.entry<0x109f70?test.banks:test.height;c.r[29].d[0]=stack;c.r[31].d[0]=returned;
    if(test.entry==0x10ae48) {
        st32(descriptor+4,test.loaded?0x2800:~0u);st16(descriptor+16,1);
        st16(descriptor+28,2);st32(descriptor+92,pixels);st32(descriptor+100,pixels);
        st32(0xa7a748,0x2000);
        c.r[4].d[0]=12;c.r[5].d[0]=test.width;c.r[6].d[0]=test.height;c.r[7].d[0]=test.color?191:0;
        // A pending bank request does not replace the previously published
        // bank. Conversion must inspect the committed source owner.
        st16(descriptor+304,2);st16(descriptor+306,0);
        if(native_execution && test.loaded) {
            check(at1_tim2_transfer::publish(c,0,at1_texture_manager::image(descriptor,true,0)),
                  "failed to seed preceding native palette");
            images.clear();
        }
    }
    if(native_execution) {st32(descriptor,dead_image);st32(descriptor+4,dead_palette);}
    c.budget=1000000;
    if(native_execution){g_watch_base=descriptor+112;g_watch_end=descriptor+304;g_watch_on=true;}
    return c;
}
void run(Cpu &c,unsigned pc,bool native_execution) {(native_execution?native:raw)(c,pc,0);}
void resume(Cpu &c) {
    c.pc=c.r[31].w[0];
    for(unsigned n=0;c.pc!=returned && n<16;++n) {
        const auto pc=c.pc;
        if(pc>=0x109798 && pc<0x1098a4)reorder(c,pc);
        else if(pc>=0x1098a4 && pc<0x10998c)repack32(c,pc);
        else if(pc>=0x10998c && pc<0x109a8c)convert16(c,pc);
        else if(pc>=0x109f70 && pc<0x10a064)dimensions(c,pc);
        else if(pc>=0x10ab24 && pc<0x10abd8)expand16(c,pc);
        else if(pc>=0x10ad84 && pc<0x10ae48)luminance(c,pc);
        else if(pc>=0x10b178 && pc<0x10b1e8)palette_copy(c,pc);
        else run(c,pc,true);
    }
    check(c.pc==returned,"source continuation failed to restore caller");
}
struct Result {
    std::array<std::uint8_t,112> descriptor;
    std::vector<std::uint8_t> payloads;
    std::vector<Image> images;
    std::vector<Call> calls;
    Cpu registers;
    unsigned entry{};
};
Result finish(Cpu c) {
    check(c.pc==returned && c.r[29].w[0]==stack,"constructor return or stack changed");
    Result r{};std::memcpy(r.descriptor.data(),PS2_RAM+descriptor,112);
    r.payloads.assign(PS2_RAM+pixels,PS2_RAM+pixels+0x20000);
    r.payloads.insert(r.payloads.end(),PS2_RAM+heap,PS2_RAM+next_alloc);
    r.images=images;r.calls=calls;r.registers=c;r.entry=case_entry;return r;
}
Result execute(const Case &test,bool native_execution) {
    auto c=seed(test,native_execution);run(c,test.entry,native_execution);return finish(c);
}
void same(const Result &a,const Result &b) {
    check(a.entry==b.entry,"compared unrelated source constructors");
    check(!std::memcmp(a.descriptor.data()+8,b.descriptor.data()+8,24) &&
          !std::memcmp(a.descriptor.data()+40,b.descriptor.data()+40,72),
          "source CPU dimensions or payload ownership changed");
    std::uint64_t before{},after{};
    std::memcpy(&before,a.descriptor.data()+32,8);std::memcpy(&after,b.descriptor.data()+32,8);
    check(after==(a.entry>=0x109f70 ? before&scene_source::material_texture_fields : before),
          "native sampler differs from source policy or retained placement bits");
    unsigned image_slot{},palette_slot{};
    std::memcpy(&image_slot,b.descriptor.data(),4);std::memcpy(&palette_slot,b.descriptor.data()+4,4);
    check(image_slot==dead_image && palette_slot==dead_palette,"native constructor rewrote retired placement slots");
    check(a.payloads==b.payloads,"source pixel conversion or copied ownership changed");
    check(a.images==b.images,"native image publication differs from actual SDK source upload");
    check(a.calls==b.calls,"source CPU allocation/conversion order changed");
    for(unsigned i=16;i<24;++i)check(a.registers.r[i].d[0]==b.registers.r[i].d[0],"callee-saved source register changed");
    check(a.registers.r[30].d[0]==b.registers.r[30].d[0],"source frame pointer changed");
}
void images_case() {
    unsigned cases{};
    for(auto entry:{0x10a064u,0x10a234u})for(auto format:{0u,1u,2u,10u,19u,20u,27u,36u,44u})
        for(bool color:{false,true})for(bool loaded:{false,true}) {
            const Case test{entry,format,32,16,0,color,loaded};
            auto oracle=test;oracle.loaded=true;
            const auto a=execute(oracle,false),b=execute(test,true);same(a,b);
            check(b.images.size()==std::size_t(entry==0x10a064),"eager/deferred native publication changed");
            check(!graphics_calls,"native source used graphics transport");++cases;
        }
    std::printf("%u actual image constructor cases\n",cases);
}
void palettes_case() {
    unsigned cases{};
    for(auto entry:{0x109a8cu,0x109c24u,0x109d88u,0x109e94u})for(auto colors:{16u,256u})
        for(auto banks:{1u,3u})for(bool color:{false,true})for(auto format:{0u,1u}) {
            const Case test{entry,colors==256?19u:20u,colors,format,banks,color,true};
            const auto a=execute(test,false),b=execute(test,true);same(a,b);
            check(!graphics_calls,"native palette source used graphics transport");++cases;
        }
    std::printf("%u actual palette constructor cases\n",cases);
}
void conversion_case() {
    unsigned cases{};
    for(unsigned from=0;from<5;++from)for(unsigned to=0;to<5;++to)
        for(bool resident:{false,true})for(bool alpha:{false,true}) {
            const Case test{0x10ae48,19,from,to,1,alpha,resident};
            const auto before=execute(test,false),after=execute(test,true);same(before,after);
            check(after.images.size()==std::size_t(resident),"source palette residency changed");
            check(!graphics_calls,"converted source palette used graphics transport");++cases;
        }
    std::printf("%u actual palette channel conversion cases\n",cases);
}
void suspend_case() {
    for(const Case test:std::array<Case,4>{{{0x109a8c,19,256,2,1,true,true},
        {0x109d88,20,16,0,3,true,true},{0x10a064,2,32,16,0,true,true},
        {0x10ae48,19,2,0,1,false,true}}}) {
        const auto expected=execute(test,true);
        // Suspend at every allocator/copy/converter boundary. Source locals
        // and original continuation PCs carry the in-progress construction.
        for(unsigned pause=1;pause<=expected.calls.size();++pause) {
            auto c=seed(test,true,pause);run(c,test.entry,true);
            check(c.pc==paused,"source suspension did not unwind");
            resume(c);same(expected,finish(c));
        }
    }
}
void readiness_case() {
    for(unsigned entry:{0x109a8cu,0x109c24u,0x109d88u,0x109e94u,0x10a064u,0x10a234u}) {
        const unsigned part=entry<0x109f70;
        const Case test{entry,part?19u:0u,part?256u:32u,part?0u:16u,part?3u:0u,true,true};
        auto c=seed(test,true,1);
        const at1_tim2_transfer::Upload old_image{{descriptor,0,0},1,1,0,{PS2_RAM+pixels,4}};
        auto old_palette=old_image;old_palette.source.part=1;
        check(at1_tim2_transfer::publish(c,0,old_image) && at1_tim2_transfer::publish(c,0,old_palette),
              "could not seed previous native source revision");
        images.clear();run(c,entry,true);
        check(c.pc==paused,"constructor did not expose its real CPU continuation");
        check(!at1_tim2_transfer::published({descriptor,part,0}) &&
               at1_tim2_transfer::published({descriptor,1u-part,0}),
              "suspended constructor retained old readiness or invalidated another source part");
        resume(c);finish(c);
        const bool eager=entry==0x109a8c || entry==0x109d88 || entry==0x10a064;
        check(at1_tim2_transfer::published({descriptor,part,0})==eager,
              "source publication readiness did not follow eager/deferred ownership");
    }
}
template<class F> void rejects(F call) {bool rejected{};try{call();}catch(const std::runtime_error&){rejected=true;}check(rejected,"source boundary accepted invalid input");}
void guards_case() {
    const Case test{0x10a064,0,32,16,0,false,true};
    auto c=seed(test,true);accept=false;rejects([&]{run(c,test.entry,true);});
    check(!at1_tim2_transfer::published({descriptor,0,0}),"failed publication marked an image ready");
    c=seed(test,true);at1_tim2_transfer::submit.store(nullptr);rejects([&]{run(c,test.entry,true);});
    c=seed(test,true);st8(0x10a064,ld8(0x10a064)^1);rejects([&]{run(c,test.entry,true);});
    st8(0x10a064,ld8(0x10a064)^1);c=seed(test,true);run(c,test.entry,true);finish(c);
    for(auto pc:{0x109bd0u,0x109becu,0x109d54u,0x109e44u,0x109f48u,0x10a1f0u,0x10a204u})
        rejects([&]{c=seed(test,true);run(c,pc,true);});
    for(auto pc:{0x10ca18u,0x10ca64u})rejects([&]{retired(c,pc);});
    const Case converted{0x10ae48,19,2,0,1,false,true};
    c=seed(converted,true);accept=false;rejects([&]{run(c,converted.entry,true);});
    c=seed(converted,true);st8(0x10ae48,ld8(0x10ae48)^1);rejects([&]{run(c,converted.entry,true);});
    st8(0x10ae48,ld8(0x10ae48)^1);c=seed(converted,true);run(c,converted.entry,true);finish(c);
    for(auto pc:{0x10b118u,0x10b128u,0x10b134u,0x10b140u})
        rejects([&]{c=seed(converted,true);run(c,pc,true);});
}
}
int main(int argc,char **argv) {
    try {
        check(argc==3,"requires retail ELF and case");
        std::ifstream input(argv[1],std::ios::binary);check(bool(input),"missing ELF");
        input.seekg(0x1000);input.read(reinterpret_cast<char*>(PS2_RAM+0x100000),9938616);
        check(bool(input),"short ELF");source_memory_revision::replace_ram(PS2_RAM);
        const std::string test=argv[2];
        if(test=="images")images_case();else if(test=="palettes")palettes_case();else if(test=="conversion")conversion_case();
        else if(test=="suspend")suspend_case();else if(test=="readiness")readiness_case();else if(test=="guards")guards_case();
        else throw std::runtime_error("unknown case");
        std::printf("PASS %s\n",test.c_str());return 0;
    } catch(const std::exception &error) {std::fprintf(stderr,"FAIL %s\n",error.what());return 1;}
}
