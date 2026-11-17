// Synthetic module functions; production dispatch/run_guest/context copy are compiled unchanged.
#include "ps2/generated.hpp"
#include "ps2/system.hpp"
#include <cassert>
#include <cstring>
#include <stdexcept>
#include <vector>
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{};
alignas(64) std::uint8_t g_spr[16384]{};
Options g_options;
bool stopped=false;
std::uint32_t slow_ld32(std::uint32_t){std::abort();}
void halt(const std::string&){stopped=true;}
bool halted(){return stopped;}
void set_budget(Cpu& c,std::int64_t n){c.budget=n;}
namespace ee::live {bool translate_missing(std::uint32_t){return false;}}
#include "context.inc"
namespace kernel {
bool g_in_handler=false;
std::vector<std::uint32_t> g_guest_calls;
constexpr std::uint32_t kKernelStackTop=0x80000;
#include "run_guest.inc"
}
}
namespace {
constexpr unsigned A=0x1000000,B=0x1001000,C=0x1002000;
int mode=0;
void leaf(ps2::Cpu& c,unsigned,unsigned){
    assert(c.base==C); c.r[2].w[0]=37; c.pc=ps2::kHandlerReturn;
    if(mode==2)throw std::runtime_error("fixture");
    if(mode==3)ps2::stopped=true;
}
void child(ps2::Cpu& c,unsigned,unsigned){
    assert(c.base==B);const auto result=ps2::kernel::run_guest(c,C,0,0,0,0);
    assert(c.base==B);assert(result==37);c.r[2].w[0]=41;c.pc=ps2::kHandlerReturn;
}
void outer(ps2::Cpu& c,unsigned,unsigned){
    assert(c.base==A);
    const auto result=ps2::kernel::run_guest(c,mode==1?0x2000000:B,1,2,3,0);
    assert(c.base==A);if(mode==0)assert(result==41);
    c.pc=ps2::kHandlerReturn;
}
}
int main(){
    const std::uint16_t entries[]={1};
    const ps2::UnitInfo units[]={{0,4,outer,entries},{0,4,child,entries},{0,4,leaf,entries}};
    const ps2::ModuleInfo modules[]={{"A",A,4,nullptr,0,units,1},{"B",B,4,nullptr,0,units+1,1},{"C",C,4,nullptr,0,units+2,1}};
    ps2::register_modules(modules,3);
    for(mode=0;mode<4;++mode){
        ps2::Cpu c{};c.base=0x12345678;c.pc=0x8760;c.budget=100;c.cop0[12]=0x10001;
        c.r[4].w[0]=0xabc;ps2::stopped=false;ps2::kernel::g_in_handler=false;ps2::kernel::g_guest_calls.clear();
        bool caught=false;
        try{ps2::kernel::run_guest(c,A,0,0,0,0);}catch(const std::runtime_error&){caught=true;}
        assert(c.base==0x12345678);assert(caught==(mode==2));
        if(!caught){assert(c.pc==0x8760);assert(c.r[4].w[0]==0xabc);assert(c.cop0[12]==0x10001);assert(!ps2::kernel::g_in_handler);assert(ps2::kernel::g_guest_calls.empty());}
        // Exception cleanup of other kernel state is deliberately outside this fix.
    }
    mode=0;ps2::stopped=false;ps2::kernel::g_in_handler=false;ps2::kernel::g_guest_calls.clear();
    ps2::Cpu c{};c.base=99;c.pc=C;c.budget=100;
    ps2::dispatch(c,0,0);assert(c.base==C); // Preserve top-level dispatch's historical persistent base.
    c.base=77;c.pc=ps2::kIdle;ps2::dispatch(c,0,0);assert(c.base==77);
    c.pc=ps2::kUnwind|C;ps2::dispatch(c,0,0);assert(c.base==77);
}
