#include "at1_resource_lifecycle_source.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {
using namespace ps2;
constexpr unsigned stack=0x1f00000,returned=0x12345678;
unsigned checks{},cases{},calls{};bool native_mode{};
void check(bool value,const char *why){++checks;if(!value)throw std::runtime_error(why);}
void callee(Cpu &c,unsigned,unsigned){check(!native_mode,"native caller retained a VRAM allocator");++calls;c.pc=c.r[31].w[0];}
}
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
std::uint64_t slow_ld64(unsigned){throw std::runtime_error("unexpected resource MMIO read");}
std::uint32_t slow_ld32(unsigned a){return slow_ld64(a);}
std::uint16_t slow_ld16(unsigned a){return slow_ld64(a);}
std::uint8_t slow_ld8(unsigned a){return slow_ld64(a);}
void slow_st64(unsigned,std::uint64_t){throw std::runtime_error("unexpected resource MMIO write");}
void slow_st32(unsigned a,std::uint32_t v){slow_st64(a,v);}
void slow_st16(unsigned a,std::uint16_t v){slow_st64(a,v);}
void slow_st8(unsigned a,std::uint8_t v){slow_st64(a,v);}
void slow_ld128(unsigned,Reg128&){throw std::runtime_error("unexpected resource FIFO read");}
void slow_st128(unsigned,const Reg128&){throw std::runtime_error("unexpected resource FIFO write");}
}
namespace {
#include "vram_retirement_oracle.inc"
Cpu seed(bool current) {
    native_mode=current;calls=0;std::memset(PS2_RAM+stack-512,0xa5,512);
    std::memset(PS2_SPR,0xb7,kScratchpadSize);

    Cpu c{};for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x1234000000000000ull+i;c.r[i].d[1]=0x5678000000000000ull+i;}
    c.r[29].d[0]=stack;c.r[31].d[0]=returned;c.budget=1000000;return c;
}
void caller_case() {
    for(const auto &item:callers) {
        auto old=seed(false);item.raw(old);check(calls==1,"raw source caller changed");
        std::array<unsigned char,512> frame;std::memcpy(frame.data(),PS2_RAM+stack-512,512);
        auto now=seed(true);const std::vector<std::uint8_t> pool(PS2_RAM+0x8be350,PS2_RAM+0x8be380);item.native(now);
        check(std::equal(pool.begin(),pool.end(),PS2_RAM+0x8be350),"native caller changed retired allocator storage");
        check(calls==0 && now.pc==item.last && old.pc==item.last,"native continuation changed");
        check(now.budget==old.budget+2,"retired call still consumes CPU budget");
        for(unsigned i=0;i<32;++i)if(i!=4 && i!=31)check(!std::memcmp(&now.r[i],&old.r[i],sizeof(Reg128)),"real source register changed");
        check(!std::memcmp(frame.data(),PS2_RAM+stack-512,512),"real source frame changed");
        for(unsigned i=0;i<kScratchpadSize;++i)check(PS2_SPR[i]==0xb7,"native resource touched scratch output");
        ++cases;
    }
}
template<class F> void rejects(F call){bool rejected{};try{call();}catch(const std::runtime_error&){rejected=true;}check(rejected,"retired source was accepted");}
void retired_case(){
    for(const auto &item:retired){
        auto c=seed(true);
        const std::vector<std::uint8_t> pool(PS2_RAM+0x8be350,PS2_RAM+0x8be380);
        rejects([&]{item.run(c,item.pc);});
        check(std::equal(pool.begin(),pool.end(),PS2_RAM+0x8be350),"retired entry changed allocator storage");
        ++cases;
    }
}
void guards_case(){
    for(const auto &item:callers){
        auto c=seed(true);item.native(c);
        st8(item.first,ld8(item.first)^1);c=seed(true);rejects([&]{item.native(c);});
        st8(item.first,ld8(item.first)^1);c=seed(true);item.native(c);
        const auto saved=c;std::vector<std::uint8_t> ram(PS2_RAM,PS2_RAM+kRamSize);
        std::memset(PS2_RAM,0,kRamSize);c={};std::memcpy(PS2_RAM,ram.data(),ram.size());c=saved;
        source_memory_revision::replace_ram(PS2_RAM);resource_lifecycle_source::authenticate();++cases;
    }
}
}
int main(int argc,char **argv){
    try{
        check(argc==3,"requires retail ELF and case");std::ifstream input(argv[1],std::ios::binary);
        check(bool(input),"missing ELF");input.seekg(0x1000);
        input.read(reinterpret_cast<char*>(PS2_RAM+0x100000),9938616);check(bool(input),"short ELF");
        source_memory_revision::replace_ram(PS2_RAM);const std::string mode=argv[2];
        if(mode=="callers")caller_case();else if(mode=="retired")retired_case();else if(mode=="guards")guards_case();else throw std::runtime_error("unknown case");
        std::printf("PASS %s: %u scenarios, %u checks\n",mode.c_str(),cases,checks);return 0;
    }catch(const std::exception &error){std::fprintf(stderr,"FAIL %s\n",error.what());return 1;}
}
