#pragma once
#include "at1_widescreen.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
#define LOAD(N,T) T slow_ld##N(std::uint32_t) {throw std::runtime_error("unexpected IO load");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T) {throw std::runtime_error("unexpected IO store");}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
bool preempt(Cpu&) {throw std::runtime_error("unexpected preemption in bounded slice");}
void breakpoint(Cpu&,std::uint32_t) {throw std::runtime_error("unexpected EE breakpoint");}
}
using namespace ps2;
void check(bool v,const char*s){if(!v)throw std::runtime_error(s);}
namespace ps2 { void slow_ld128(std::uint32_t,Reg128&){throw std::runtime_error("IO128");} void slow_st128(std::uint32_t,const Reg128&){throw std::runtime_error("IO128");} }

#include <cstdio>
void rounding(Cpu&,unsigned);void decompose(Cpu&,unsigned);void fontindex(Cpu&,unsigned);void setup(Cpu&,unsigned);void wrap(Cpu&,unsigned);void glyphs(Cpu&,unsigned);void width(Cpu&,unsigned);void width_inner(Cpu&,unsigned);void right(Cpu&,unsigned);void center(Cpu&,unsigned);void draw(Cpu&,unsigned);void token(Cpu&,unsigned);void character(Cpu&,unsigned);void setfont(Cpu&,unsigned);void setscale(Cpu&,unsigned);void setcolor(Cpu&,unsigned);void descriptor(Cpu&,unsigned);
void unit_0001(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected flush");}
void unit_0003(Cpu&c,unsigned e,unsigned){check(e==249||e==209||e==175||e==92||e==108,"state endpoint");c.pc=c.r[31].w[0];}
void unit_0004(Cpu&c,unsigned e,unsigned d){if(e==194)fontindex(c,d);else if(e==244)setfont(c,d);else if(e==246)setscale(c,d);else if(e==247)setcolor(c,d);else {std::cerr<<"font entry "<<e<<"\n";throw std::runtime_error("font setup endpoint");}}
void unit_00B5(Cpu&c,unsigned e,unsigned d){if(e==72){decompose(c,d);return;}if(e==254)c.r[2].sd[0]=std::strlen(reinterpret_cast<const char*>(g_ram+c.r[4].w[0]));else if(e==225){auto n=std::snprintf(reinterpret_cast<char*>(g_ram+c.r[4].w[0]),64,"%d",std::int32_t(c.r[6].w[0]));c.r[2].sd[0]=n;}else throw std::runtime_error("string endpoint");c.pc=c.r[31].w[0];}
void unit_00B4(Cpu&c,unsigned e,unsigned d){check(e==132,"round endpoint");rounding(c,d);}
void unit_0006(Cpu&c,unsigned e,unsigned d){switch(e){case 10:c.r[31].w[0]=0x118248;draw(c,d);break;case 129:c.r[2].w[0]=0;c.pc=c.r[31].w[0];break;case 132:setup(c,d);break;case 136:wrap(c,d);break;case 138:glyphs(c,d);break;case 159:width(c,d);break;case 161:width_inner(c,d);break;case 178:right(c,d);break;case 175:center(c,d);break;case 234:token(c,d);break;case 231:character(c,d);break;default:std::cerr<<"entry "<<e<<"\n";throw std::runtime_error("numeric endpoint");}}
