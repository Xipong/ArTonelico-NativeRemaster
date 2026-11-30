// The final production AOT runs unchanged. SDK scheduling and native draw
// admission are controlled external boundaries; source RAM and packet effects
// are compared with the original AOT, including suspension at every SDK call.
#include "ps2/cpu.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <span>
#include <stdexcept>
#include <vector>
using namespace ps2;
namespace ps2 { inline constexpr unsigned kRamSize=32u<<20; std::uint8_t PS2_RAM[kRamSize]{}; }
std::map<unsigned,std::uint8_t> ram;
std::vector<std::array<unsigned,4>> sdk_calls;
unsigned native_draws{}, guest_draws{}, yield_call{}, call_index{}, draw_mode{};
bool instrumented{}, pending{}, hse_active{}, prefix_ready{};
unsigned completions{}, claims{};
constexpr unsigned context=0x1700000, gp=0xa7ea70, stack=0x1800000, suspended=0xfeed0000;
constexpr unsigned kMaxDepth=192;
void check(bool ok,const char *why){if(!ok)throw std::runtime_error(why);}
std::uint64_t ld64(unsigned a){std::uint64_t v=0;for(unsigned i=0;i<8;++i)v|=std::uint64_t(ram[a+i])<<(8*i);return v;}
unsigned ld32(unsigned a){return unsigned(ld64(a));}
void st64(unsigned a,std::uint64_t v){for(unsigned i=0;i<8;++i)ram[a+i]=std::uint8_t(v>>(8*i));}
void st32(unsigned a,unsigned v){for(unsigned i=0;i<4;++i)ram[a+i]=std::uint8_t(v>>(8*i));}
void set32(Reg128 &r,unsigned v){r.sd[0]=static_cast<std::int32_t>(v);}
namespace at1::native_packets { void discard_pending(){pending=false;} }
namespace ps2::at1_hse_dma_hooks {
void flush_begin(Cpu &){check(!hse_active,"a suspended HSE flush was begun again");hse_active=true;}
void flush_complete(Cpu &){check(hse_active,"HSE completed without an active flush");hse_active=false;++completions;prefix_ready=true;}
}
namespace ps2::at1_text {
bool observe(Cpu &c,unsigned){
    if(draw_mode==0 || (draw_mode==2 && !prefix_ready))return false;
    check(!hse_active,"caption overtook a suspended flush");
    ++native_draws;c.pc=0xbeef1234;return true;
}
bool take_dialogue_prefix(Cpu &){return draw_mode==2 && !prefix_ready;}
}
namespace ps2::at1_desktop_pointer {
struct Boundary {void before_draw(Cpu &,std::span<const std::uint8_t>) {}};
Boundary &session(){static Boundary boundary;return boundary;}
}
void current_flush(Cpu &,unsigned,unsigned);
void unit_0001(Cpu &c,unsigned,unsigned d){current_flush(c,0x10694c,d);}
void helper(Cpu &c,unsigned id){
    sdk_calls.push_back({id,c.r[4].w[0],c.r[5].w[0],c.r[6].w[0]});
    ++call_index;
    if(instrumented && id==239 && pending){pending=false;++claims;}
    c.pc=call_index==yield_call?suspended:c.r[31].w[0];
}
void unit_008F(Cpu &c,unsigned id,unsigned){helper(c,id);}
void unit_008B(Cpu &c,unsigned id,unsigned){helper(c,id);}
void unit_0006(Cpu &c,unsigned,unsigned){
    check(c.r[4].w[0]==context && c.r[5].w[0]==0x12345678,"guest draw arguments changed");
    ++guest_draws;c.pc=c.r[31].w[0];
}
// COMPOSED_ACTION_BODIES
Cpu seed(unsigned bank,unsigned mode){
    ram.clear();
    st32(context+48,mode==1?0:30);st32(context+100,mode==2?0xffffffff:0);
    st32(context+64,bank);st32(context+4,0x70000000+bank*8192);st32(context,0x700001e0+bank*8192);
    st32(gp-32400+bank*4,0x80000000+bank*8192);st32(0xade670+816,0x1000a000);
    for(unsigned i=0;i<2;++i)st32(gp-32408+i*4,0x70000000+i*8192);
    st32(0x1200000,0x12345678);
    Cpu c{};c.r[4].d[0]=c.r[22].d[0]=c.r[23].d[0]=context;c.r[28].d[0]=gp;
    c.r[15].d[0]=0x1200000;c.r[29].d[0]=stack;c.r[31].d[0]=0x123456;c.budget=10000;
    return c;
}
void reset(unsigned stop,bool enabled){
    sdk_calls.clear();pending=true;hse_active=false;prefix_ready=false;
    completions=claims=native_draws=guest_draws=call_index=0;yield_call=stop;instrumented=enabled;
}
int main(){try{
    unsigned cases=0;
    for(unsigned bank=0;bank<2;++bank)for(unsigned mode=0;mode<3;++mode)for(unsigned stop=0;stop<=4;++stop){
        const auto initial=seed(bank,mode), before=initial;const auto memory=ram;
        auto run=[&](bool enabled){
            ram=memory;reset(stop,enabled);pending=mode!=1;Cpu c=before;unsigned entry=0x10694c;
            for(unsigned n=0;n<2;++n){
                (enabled?current_flush:original_flush)(c,entry,0);
                if(c.pc!=suspended)break;
                if(enabled)check(hse_active && completions==0,"yield completed the native lifetime early");
                entry=c.r[31].w[0];yield_call=0;
            }
            return c;
        };
        const auto old=run(false);const auto old_memory=ram;const auto old_calls=sdk_calls;
        const auto current=run(true);
        check(!std::memcmp(&old,&current,sizeof old),"composed flush changed guest CPU continuation");
        check(ram==old_memory && sdk_calls==old_calls,"composed flush changed packet bytes or SDK actions");
        check(current.pc==before.r[31].w[0] && current.r[29].w[0]==stack,"flush did not restore caller frame");
        check(!pending && !hse_active && completions==1,"flush left native work live or completed twice");
        check(claims==(mode==0?1u:0u),"caption was replayed or consumed by an empty/rejected flush");
        const auto prior=claims;auto replay=initial;helper(replay,239);
        check(claims==prior,"later DMA replayed a retired caption");++cases;
    }
    // Declined native replacement must execute the same original draw and
    // guest continuation. Accepted replacement must publish once, including
    // when its prerequisite flush suspends at any SDK boundary.
    for(unsigned mode=0;mode<3;++mode)for(unsigned stop=0;stop<=4;++stop){
        Cpu initial=seed(0,0);const auto memory=ram;draw_mode=mode;
        if(!mode){
            reset(0,false);auto old=initial;original_dialogue(old,0x1401e0,0);
            const auto old_memory=ram;
            ram=memory;reset(0,true);auto current=initial;current_dialogue(current,0x1401e0,0);
            check(!std::memcmp(&old,&current,sizeof old) && ram==old_memory,"declined native label changed guest draw");
            check(guest_draws==1 && native_draws==0,"declined label lost or duplicated original output");
        }else{
            reset(stop,true);auto c=initial;current_dialogue(c,0x1401e0,0);
            if(c.pc==suspended){
                check(native_draws==0 && guest_draws==0 && hse_active,"suspended draw published early");
                yield_call=0;current_flush(c,c.r[31].w[0],0);
                check(c.pc==0x1401e0,"flush resumed the wrong caption continuation");
                current_dialogue(c,0x1401e0,0);
            }
            check(native_draws==1 && guest_draws==0,"native caption was lost or drawn twice");
            check(c.pc==0xbeef1234 && !hse_active,"native caption did not finish its caller");
            if(mode==2)check(ld32(context+48)==0 && completions==1,"prefix flush did not finish before drawing");
        }
        ++cases;
    }
    std::cout<<"PASS "<<cases<<" final-composition draw, packet, lifetime and suspension cases\n";
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
