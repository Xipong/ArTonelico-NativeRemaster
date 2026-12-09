#pragma once

#include "at1_battle_hud.hpp"
#include "at1_widescreen.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <array>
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
void arrow(Cpu&,unsigned);void frame(Cpu&,unsigned);void caps(Cpu&,unsigned);
void sprite_wrapper(Cpu&,unsigned);void fill(Cpu&,unsigned);void fill_wrapper(Cpu&,unsigned);
void strip(Cpu&,unsigned);void rotate_x(Cpu&,unsigned);void rotate_y(Cpu&,unsigned);
namespace ps2 {void slow_st128(std::uint32_t,const Reg128&){throw std::runtime_error("IO128");}}
void unit_0003(Cpu &c,unsigned e,unsigned){check(e==175||e==92||e==108||e==247||e==251,"state endpoint");c.pc=c.r[31].w[0];}
void unit_0004(Cpu &c,unsigned e,unsigned d){if(e==248)rotate_x(c,d);else if(e==249)rotate_y(c,d);else{check(e==290,"residency endpoint");c.pc=c.r[31].w[0];}}
void unit_0001(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected DMA flush");}
void scaled_sprite(Cpu&,unsigned);void strip_init(Cpu&,unsigned);void geometry_strip(Cpu&,unsigned);
void unit_0008(Cpu&c,unsigned e,unsigned d){if(e==269)strip_init(c,d);else if(e==270)strip(c,d);else throw std::runtime_error("strip endpoint");}
void unit_0005(Cpu&c,unsigned e,unsigned d){if(e==24)caps(c,d);else if(e==30)sprite_wrapper(c,d);else if(e==39)fill(c,d);else if(e==88)fill_wrapper(c,d);else if(e==99)scaled_sprite(c,d);else throw std::runtime_error("unknown leaf");}
void unit_0006(Cpu&,unsigned,unsigned){throw std::runtime_error("negative frame index");}
void cached_text(Cpu&,unsigned);void frame_init(Cpu&,unsigned);void geometry(Cpu&,unsigned);
void unit_0007(Cpu&c,unsigned e,unsigned d){if(e==185)frame_init(c,d);else if(e==188)frame(c,d);else throw std::runtime_error("unexpected frame endpoint");}
