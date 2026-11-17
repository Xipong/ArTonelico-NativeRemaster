// Public save_state/load_state + production native-module dispatch. No game data.
#include "ps2/generated.hpp"
#include "ps2/system.hpp"
#include "hw.hpp"
#include <cstdio>
#include <array>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>
namespace {
int failed=0;
void check(bool ok,const char* why) { if(!ok){++failed;std::printf("FAIL %s\n",why);} }
void before(ps2::Cpu& c,std::uint32_t,std::uint32_t){ps2::set32(c.r[2],1);c.pc=c.r[31].w[0];}
void after(ps2::Cpu& c,std::uint32_t,std::uint32_t){ps2::set32(c.r[2],2);c.pc=c.r[31].w[0];}
std::vector<std::uint8_t> read(const char* p) {std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
}
int main(int argc,char** argv) {
    if(argc!=2)return 2;
    constexpr std::uint32_t base=0x1000000;
    // 126 NOPs then jr ra / addiu v0: only the last (delay-slot) word differs.
    // Spot checks of unchanged early words must not be mistaken for a rematch.
    std::uint32_t a[128]{},b[128]{},ca[256]{},cb[256]{};
    a[126]=b[126]=0x03e00008;a[127]=0x24020001;b[127]=0x24020002;
    for(unsigned i=0;i<128;++i){ca[2*i]=cb[2*i]=4*i;ca[2*i+1]=a[i];cb[2*i+1]=b[i];}
    const std::uint16_t entries[128]={1};
    const ps2::UnitInfo units[]={{0,sizeof a,before,entries},{0,sizeof b,after,entries}};
    const ps2::ModuleInfo modules[]={{"before",base,sizeof a,ca,128,&units[0],1},{"after",base,sizeof b,cb,128,&units[1],1}};
    const ps2::UnitInfo empty{};ps2::register_units(&empty,0);ps2::register_modules(modules,2);
    auto& c=ps2::g_cpu;
    auto run=[&](){c.pc=base;c.r[31].w[0]=0x100000;ps2::dispatch(c,0,0);return c.r[2].w[0];};
    auto flush=[&](){c.r[3].w[0]=0x64;c.r[4].w[0]=2;ps2::syscall(c,0x100000);};
    std::memcpy(ps2::g_ram+base,a,sizeof a);check(run()==1,"initial native image A");
    check(ps2::save_state(argv[1]),"public save A");const auto state_a=read(argv[1]);
    std::memcpy(ps2::g_ram+base,b,sizeof b);
    check(ps2::save_state(argv[1]),"public save B");const auto state_b=read(argv[1]);
    check(run()==1,"save does not invalidate cached execution");
    flush();check(run()==2,"future execution cached native image B");
    check(ps2::load_state(state_a.data(),state_a.size()),"public hot load A");
    check(run()==1,"load rematches A despite identical entry word");
    check(ps2::load_state(state_b.data(),state_b.size()),"public hot load B");
    check(run()==2,"reverse hot load rematches B without recompilation");
    auto invalid=state_a;invalid[0]^=1;
    std::memcpy(ps2::g_ram+base,a,sizeof a);
    check(!ps2::load_state(invalid.data(),invalid.size()),"bad magic rejected before RAM mutation");
    check(run()==2,"preflight rejection leaves cached image untouched");
    std::memcpy(ps2::g_ram+base,b,sizeof b);flush();check(run()==2,"cache B before partial read");
    check(!ps2::load_state(state_a.data(),state_a.size()-4),"truncated tail rejected after RAM read");
    check(run()==1,"partial-read failure cannot retain future-image cache");
    // A supported warm ELF load also replaces instruction RAM, without a guest
    // FlushCache call. Its native-image cache must be rematched just like a state.
    std::vector<std::uint8_t> elf(84+sizeof b);
    std::memcpy(elf.data(),"\177ELF\1\1\1",7);
    auto put=[&](unsigned at,unsigned value){std::memcpy(elf.data()+at,&value,4);};
    put(24,base);put(28,52);put(40,32u<<16);put(44,1);
    put(52,1);put(56,84);put(60,base);put(68,sizeof b);put(72,sizeof b);
    std::memcpy(elf.data()+84,b,sizeof b);
    std::uint32_t entry=0;
    check(ps2::load_elf(elf,entry) && entry==base,"public warm ELF load B");
    check(run()==2,"warm ELF load rematches new native image B");
    // EI may now interrupt translated relocatable/window code between any two
    // instructions. The handler's real module dispatch changes the host base;
    // returning must not leave the interrupted translation using that base.
    c.cop0[12]=1;
    c.r[3].w[0]=0x12;c.r[4].w[0]=1;c.r[5].w[0]=base;
    c.r[6].w[0]=0;c.r[7].w[0]=0;ps2::syscall(c,0x100000);
    ps2::hw::dmac_set_mask(1,true);ps2::hw::dmac_raise(1);
    c.pc=0x120004;c.base=0x1800000;c.r[2].d[0]=0x12345678;
    ps2::set_interrupts(c,true);
    check(!ps2::hw::dmac_pending(),"EI dispatches the registered native handler");
    check(c.base==0x1800000 && c.pc==0x120004 && c.r[2].d[0]==0x12345678,
          "nested native handler restores interrupted module base and caller state");
    std::remove(argv[1]);std::printf("hot-load cache: %d failed\n",failed);return failed?1:0;
}
