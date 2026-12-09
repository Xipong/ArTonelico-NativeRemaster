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
void unit_0006(Cpu&,unsigned,unsigned){throw std::runtime_error("negative frame index");}
void cached_text(Cpu&,unsigned);void frame_init(Cpu&,unsigned);void geometry(Cpu&,unsigned);
void unit_0007(Cpu&c,unsigned e,unsigned d){if(e==185)frame_init(c,d);else if(e==188)frame(c,d);else throw std::runtime_error("unexpected frame endpoint");}

inline std::vector<std::uint64_t> render_text(unsigned x=37, unsigned y=39){
 constexpr unsigned ctx=0x1c00000,buffer=0x1c01000,params=0x1c10000,cache=0x1c11000;
 std::memset(g_ram+params,0,256);std::memset(g_ram+cache,0,2200);std::memset(g_ram+buffer,0,16384);
 st32(ctx,buffer);st32(ctx+48,1);st16(params+22,18*16);st16(params+24,18*16);st16(params+174,100);st16(params+176,100);
 st16(cache+60,100);st16(cache+62,100);st32(cache+2096,3);
 for(unsigned i=0;i<3;++i){st32(cache+64+i*16,(1728+x+i*18)*16);st32(cache+68+i*16,(1824+y)*16);st32(cache+72+i*16,20+i);}
 st32(cache,128);st32(cache+4,64);st32(cache+8,32);st32(cache+12,128);
 Cpu c{};c.budget=100000;c.r[4].w[0]=ctx;c.r[5].w[0]=params;c.r[6].w[0]=cache;c.r[29].w[0]=0x1d00000;c.r[31].w[0]=0x131f84;
 cached_text(c,0);check(c.pc==0x131f84,"original cached text ABI");const auto bytes=ld32(ctx)-buffer;check(bytes==160,"three original cached glyphs");
 std::vector<std::uint64_t> out(bytes/8);std::memcpy(out.data(),g_ram+buffer,bytes);return out;
}


// Observe native endpoint ownership alongside the original guest packet bytes.
struct PanelFrames {
    at1_widescreen::Patch &patch;
    std::uint64_t id{};

    auto observe(auto draw, std::uint64_t endpoints) {
        check(patch.begin_frame(++id), "begin observation frame");
        auto result = draw();
        const auto stamp = patch.finish_frame(id);
        check(stamp.frame_id == id && stamp.ui_vertices == endpoints && !stamp.movie_draws,
              "source endpoint observation count");
        return result;
    }

    void check_cache_miss() {
        Cpu cpu{};
        constexpr unsigned stack = 0x1d00000, packet = 0x1c01000;
        cpu.r[29].w[0] = stack;
        st32(stack + 48, 0x1320ac);
        cpu.r[18].w[0] = 0x58ded0;
        cpu.r[19].w[0] = 0x58dee0;
        Reg128 xyz{};
        xyz.w[0] = (1728 + 37) * 16;
        xyz.w[1] = (1824 + 39) * 16;
        xyz.w[2] = 123;
        xyz.w[3] = 456;
        cpu.r[14].w[0] = packet - 16;
        cpu.r[15] = xyz;
        st128(packet, xyz);
        auto draw = [&] {
            std::array<std::uint8_t, sizeof(Cpu)> before{};
            std::array<std::uint8_t, 64> saved_stack{};
            std::memcpy(before.data(), &cpu, sizeof(cpu));
            std::memcpy(saved_stack.data(), g_ram + stack, saved_stack.size());
            patch.observe_text_cache_miss(cpu);
            check(!std::memcmp(before.data(), &cpu, sizeof(cpu)), "cache miss changed CPU");
            check(!std::memcmp(saved_stack.data(), g_ram + stack, saved_stack.size()), "cache miss changed stack");
            check(!std::memcmp(g_ram + packet, &xyz, sizeof(xyz)), "cache miss changed XYZ");
            return 0;
        };
        observe(draw, 1);
        st32(stack + 48, 0);
        observe(draw, 0);
    }

    void check_inactive_and_movie(const auto &cases, auto render) {
        check_cache_miss();
        check(patch.text_xyz((1728 + 37) * 16) == (1728 + 37) * 16, "inactive text layout");
        for (const auto &row : cases)
            check(render(row.record, 0, 0) == row.original, "inactive source packet changed");
        check(patch.begin_frame(++id), "movie frame");
        patch.movie_packet();
        for (const auto &row : cases)
            check(render(row.record, 0, 0) == row.original, "movie source packet changed");
        const auto movie = patch.finish_frame(id);
        check(movie.frame_id == id && movie.movie_draws == 1 && !movie.ui_vertices &&
              movie.aspect == at1_widescreen::DisplayAspect::native_4_3, "movie UI observation");
    }
};
