#include "at1_graphics_sdk_source.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>

namespace extracted {void original_wait(ps2::Cpu&,unsigned);}
namespace proof {extern bool native_mode;extern std::vector<unsigned> hardware_reads;}

namespace ps2 {
Cpu g_cpu{};
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;unsigned g_watch_base{},g_watch_end{};
void watch_hit(unsigned,unsigned,const char*) {throw std::runtime_error("unexpected source watch");}
std::uint8_t slow_ld8(unsigned) {throw std::runtime_error("unexpected read8");}
std::uint16_t slow_ld16(unsigned) {throw std::runtime_error("unexpected read16");}
std::uint32_t slow_ld32(unsigned address) {
    if(proof::native_mode)throw std::runtime_error("native source polled retired hardware");
    switch(address) {
        case 0x10009000:case 0x1000a000:case 0x10003c00:case 0x10003020:
            proof::hardware_reads.push_back(address);return 0;
        default:throw std::runtime_error("unexpected read32");
    }
}
std::uint64_t slow_ld64(unsigned) {throw std::runtime_error("unexpected read64");}
void slow_ld128(unsigned,Reg128&) {throw std::runtime_error("unexpected read128");}
void slow_st8(unsigned,std::uint8_t) {throw std::runtime_error("unexpected write8");}
void slow_st16(unsigned,std::uint16_t) {throw std::runtime_error("unexpected write16");}
void slow_st32(unsigned,std::uint32_t) {throw std::runtime_error("unexpected hardware write32");}
void slow_st64(unsigned,std::uint64_t) {throw std::runtime_error("unexpected hardware write64");}
void slow_st128(unsigned,const Reg128&) {throw std::runtime_error("unexpected hardware write128");}
bool preempt(Cpu&) {throw std::runtime_error("unexpected source yield");}
std::uint32_t cfc2(Cpu &,unsigned reg) {
    if(proof::native_mode || reg!=29)throw std::runtime_error("unexpected VU status query");
    return 0;
}
}
namespace proof {
using namespace ps2;
constexpr unsigned arena=0x1100000,context=0x1110000;
struct Call {unsigned target,a,b,extra{};auto operator<=>(const Call&) const=default;};
std::vector<Call> calls;
bool native_mode{};
std::vector<unsigned> hardware_reads;
unsigned movie_object{},decoder_status{},suspend_at{};
bool suspended{};
void callback(Cpu &c,unsigned target) {
    const bool none=target==0x3a01b0 || target==0x3a02f8 || target==0x108588;
    const bool pair=target==0x3630e8 || target==0x36ae40 || target==0x14d5d8;
    calls.push_back({target,none?0:c.r[4].w[0],pair?c.r[5].w[0]:0,
                     target==0x14d5d8?c.r[6].w[0]:0});
    if(target==0x366398)set32(c.r[2],decoder_status);
    if(target==0x3630e8)st32(c.r[5].w[0],0x1140000);
    if(target==0x3a02f8) {st32(movie_object+56,0x1140000);decoder_status=3;}
    c.pc=c.r[31].w[0];
    if(target==suspend_at && !suspended) {suspended=true;c.pc|=kUnwind;}
}
void unit_0002(Cpu &c,unsigned entry,unsigned) {
    if(entry!=49)throw std::runtime_error("unexpected menu callback");
    callback(c,0x108588);
}
void unit_0013(Cpu &c,unsigned entry,unsigned) {
    if(entry!=166)throw std::runtime_error("unexpected movie callback");
    callback(c,0x14d5d8);
}
void unit_008F(Cpu &c,unsigned entry,unsigned) {
    if(entry!=132 || native_mode)throw std::runtime_error("native source entered retired wait");
    extracted::original_wait(c,0x33dd00);
}
void unit_0091(Cpu &,unsigned,unsigned) {throw std::runtime_error("source wait timed out");}
void unit_0098(Cpu &c,unsigned entry,unsigned) {
    if(entry!=323 && entry!=377)throw std::runtime_error("unexpected movie decoder callback");
    callback(c,entry==323?0x3630e8:0x363a08);
}
void unit_0099(Cpu &c,unsigned entry,unsigned) {
    if(entry!=288)throw std::runtime_error("unexpected movie status callback");
    callback(c,0x366398);
}
void unit_009A(Cpu &c,unsigned entry,unsigned) {
    if(entry!=331)throw std::runtime_error("unexpected movie frame callback");
    callback(c,0x36ae40);
}
void unit_00A8(Cpu &c,unsigned entry,unsigned) {
    if(entry!=34 && entry!=44)throw std::runtime_error("unexpected game timing callback");
    callback(c,entry==34?0x3a01b0:0x3a02f8);
}
unsigned retired_calls{};
void unit_0000(Cpu &c,unsigned entry,unsigned) {
    if(entry!=69)throw std::runtime_error("unexpected CPU allocation callback");
    calls.push_back({0x100388,c.r[4].w[0],c.r[5].w[0]});set32(c.r[2],arena);c.pc=c.r[31].w[0];
}
void unit_008A(Cpu &c,unsigned entry,unsigned) {
    if(entry!=393)throw std::runtime_error("unexpected HiP registry callback");
    calls.push_back({0x32b9d8,c.r[4].w[0],c.r[5].w[0]});c.r[2].d[0]=0;c.pc=c.r[31].w[0];
}
void unit_008B(Cpu &c,unsigned entry,unsigned) {
    if(entry==65)calls.push_back({0x32cba0,c.r[4].w[0],c.r[5].w[0]});
    else if(entry==94 && !native_mode) {
        if(c.r[4].d[0] || c.r[5].d[0] || c.r[6].w[0]!=0x177000)
            throw std::runtime_error("original packet arena arguments changed");
        ++retired_calls;
    } else throw std::runtime_error("native source reached a retired SDK owner");
    c.r[2].d[0]=0;c.pc=c.r[31].w[0];
}
void unit_008C(Cpu &c,unsigned entry,unsigned) {
    if(entry!=108 || native_mode)throw std::runtime_error("native Micro read the retired SDK context");
    set32(c.r[2],context);c.pc=c.r[31].w[0];
}
}
#include "native_sdk_oracle.inc"

namespace {
using namespace ps2;
unsigned checks{};
void check(bool value,const char *reason) {++checks;if(!value)throw std::runtime_error(reason);}
Cpu caller(unsigned object=0) {
    Cpu c{};c.budget=1000000;
    for(unsigned reg=1;reg<32;++reg)c.r[reg].d[0]=0x123400000ull+reg;
    set32(c.r[4],object);set32(c.r[29],0x1e00000);set32(c.r[31],0x100088);return c;
}
void abi(const Cpu &c,const Cpu &before) {
    check(c.pc==before.r[31].w[0] && c.r[29].d[0]==before.r[29].d[0],"source return ABI changed");
    for(unsigned reg=16;reg<=23;++reg)check(c.r[reg].d[0]==before.r[reg].d[0],"source saved register changed");
}
void init() {
    auto original=caller(),native=original;const auto before=original;
    proof::native_mode=false;proof::calls.clear();extracted::original_init(original,0x14ef5c);
    const auto expected=proof::calls;
    std::array<std::uint8_t,12> vector{};std::memcpy(vector.data(),PS2_RAM+0xa7ec00,12);
    check(proof::retired_calls==1 && expected==std::vector<proof::Call>{
          {0x100388,2048,0x190000},{0x32cba0,proof::arena,0x190000},{0x32b9d8,0x592cc0,8}},
          "original CPU arena/plugin setup changed");
    std::memset(PS2_RAM+0xa7ec00,0xa5,12);proof::calls.clear();proof::native_mode=true;
    extracted::native_init(native,0x14ef5c);abi(original,before);abi(native,before);
    check(proof::calls==expected && proof::retired_calls==1,"native initialization changed CPU ownership");
    check(!std::memcmp(vector.data(),PS2_RAM+0xa7ec00,12),"native initialization lost source model constants");
}
void common() {
    constexpr unsigned object=0x1120000,config=object+128,output=object+256,fog=object+1200,flags=object+1400;
    unsigned variants=0;
    for(bool with_fog:{false,true})for(unsigned selected:{~0u,0u,1u})for(unsigned value:{0u,1u,2u,3u,64u,65u,66u,67u}) {
        std::memset(PS2_RAM+object,0,1536);std::memset(PS2_RAM+output,0x6a,832);
        st32(object+28,with_fog?fog:0);st32(config+32,selected);st32(config+40,flags);
        st32(flags,value);st32(flags+4,value);st32(fog+4,0x3f000000);st32(fog+8,0x42c80000);st32(fog+12,0x41200000);
        st64(proof::context+56,24);
        auto original=caller(object);set32(original.r[5],config);set32(original.r[6],output);
        const auto before=original;auto native=original;
        proof::native_mode=false;extracted::original_common(original,0x335fb8);
        std::array<std::uint8_t,832> expected{};std::memcpy(expected.data(),PS2_RAM+output,expected.size());
        std::memset(PS2_RAM+output,0x6a,832);st64(proof::context+56,~0ull);
        proof::native_mode=true;extracted::native_common(native,0x335fb8);abi(original,before);abi(native,before);
        check(!std::memcmp(expected.data(),PS2_RAM+output,expected.size()),"native Micro fog/material values differ from source");
        check(native.fcr31==original.fcr31,"native Micro changed floating-point status");++variants;
    }
    check(variants==48,"incomplete source material cases");
}
void waits() {
    constexpr unsigned object=0x1130000;
    struct Result {Cpu cpu;std::array<std::uint8_t,256> object;std::vector<proof::Call> calls;};
    unsigned variants=0;
    for(unsigned mode=0;mode<5;++mode)for(unsigned suspend:{0u,0x366398u,0x363a08u,0x3a01b0u,
                                                        0x3630e8u,0x36ae40u,0x14d5d8u,0x3a02f8u}) {
        auto run=[&](bool native) {
            std::memset(PS2_RAM+object,0,256);st32(object+48,0x1234);st32(object+216,mode==4?2:1);
            st32(object+56,mode==4?0:0x1140000);st32(object+208,mode==2?1:0);
            st32(object+200,mode==3?31:0);st32(0xadea30,mode==3?8:0);
            auto c=caller(object);set32(c.r[28],0xa80000);st8(c.r[28].w[0]-28676,0);
            const auto before=c;proof::native_mode=native;proof::movie_object=object;
            proof::decoder_status=mode==0?3:0;proof::suspend_at=suspend;proof::suspended=false;
            proof::calls.clear();proof::hardware_reads.clear();
            auto entry=0x14ce04u;
            for(unsigned step=0;;++step) {
                check(step<4,"movie continuation did not finish");
                (native?extracted::native_movie:extracted::original_movie)(c,entry);
                if(c.pc==before.r[31].w[0])break;
                check(c.pc&kUnwind,"movie returned an unexplained continuation");entry=c.pc&~kUnwind;
            }
            abi(c,before);
            check(proof::hardware_reads.size()==(native?0u:4u),"movie wait hardware boundary changed");
            Result result{c,{},proof::calls};std::memcpy(result.object.data(),PS2_RAM+object,256);return result;
        };
        const auto original=run(false),native=run(true);
        check(original.object==native.object && original.calls==native.calls,"movie CPU state or callback order changed");
        check(original.cpu.r[2].d[0]==native.cpu.r[2].d[0],"movie completion status changed");++variants;
    }
    for(unsigned suspend:{0u,0x108588u}) {
        std::vector<proof::Call> expected;
        for(bool native:{false,true}) {
            auto c=caller();const auto before=c;set32(c.r[29],c.r[29].w[0]-32);
            for(unsigned i=0;i<3;++i)st64(c.r[29].w[0]+i*8,c.r[16+i].d[0]);
            st64(c.r[29].w[0]+24,c.r[31].d[0]);
            proof::native_mode=native;proof::calls.clear();proof::hardware_reads.clear();
            proof::suspend_at=suspend;proof::suspended=false;
            auto entry=0x30c34cu;
            for(unsigned step=0;;++step) {
                check(step<3,"menu exit did not finish");
                (native?extracted::native_menu_exit:extracted::original_menu_exit)(c,entry);
                if(c.pc==before.r[31].w[0])break;
                check(c.pc&kUnwind,"menu exit returned an unexplained continuation");entry=c.pc&~kUnwind;
            }
            abi(c,before);check(proof::hardware_reads.size()==(native?0u:4u),"menu wait hardware boundary changed");
            if(!native)expected=proof::calls;
            else check(proof::calls==expected && expected.size()==1 && expected[0].target==0x108588,
                       "menu exit lost its real CPU callback");
        }
    }
    check(variants==40,"incomplete movie source states");
}
void guards() {
    for(unsigned at:{0x14ef88u,0x335fb8u,0x14ce1cu,0x30c358u}) {
        const auto byte=ld8(at);st8(at,byte^1);bool rejected=false;auto c=caller();const auto calls=proof::calls.size();
        try {extracted::native_init(c,0x14ef5c);} catch(const std::runtime_error &) {rejected=true;}
        check(rejected && calls==proof::calls.size(),"changed source entered native CPU initialization");
        st8(at,byte);graphics_sdk_source::require_source();
    }
    for(const auto &entry:extracted::retired) {
        auto c=caller();const auto before=c;bool rejected=false;
        try {entry.run(c,entry.pc);} catch(const std::runtime_error &) {rejected=true;}
        check(rejected && !std::memcmp(&before,&c,sizeof c),"retired SDK entry ran a transport implementation");
    }
}
}
int main(int argc,char **argv) {
    try {
        check(argc==2,"expected retail ELF");std::ifstream input(argv[1],std::ios::binary);
        const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
        check(elf.size()==9974324,"retail ELF missing");std::memcpy(ps2::PS2_RAM+0x100000,elf.data()+0x1000,0x97a6b8);
        ps2::source_memory_revision::replace_ram(ps2::PS2_RAM);
        init();common();waits();guards();
        std::cout<<"PASS native SDK source lifecycle: CPU arena/plugin setup, 48 Micro policies, 40 movie states and menu continuations, "
                 <<std::size(extracted::retired)<<" rejected entries, "<<checks<<" checks\n";
        return 0;
    } catch(const std::exception &error) {std::cerr<<error.what()<<'\n';return 1;}
}
