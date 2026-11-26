#include "at1_native_fog.hpp"
#include "ps2/generated.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>

namespace ps2 {
std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on = false;
std::uint32_t g_watch_base = 0, g_watch_end = 0;
void watch_hit(std::uint32_t, std::uint32_t, const char *) { std::abort(); }
bool preempt(Cpu &) { std::abort(); }
void breakpoint(Cpu &, std::uint32_t) { std::abort(); }
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { std::abort(); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { std::abort(); }
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
}

#include "native_fog_original.inc"

int main(int argc, char **argv) { try {
    using namespace ps2;
    using at1_native_fog::Color;
    if (argc != 2) throw std::runtime_error("retail ELF required");
    std::ifstream file(argv[1],std::ios::binary);
    const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(file)),{});
    const auto word = [&](unsigned at) { return load<std::uint32_t>(elf.data()+at); };
    for (unsigned i=0; i<load<std::uint16_t>(elf.data()+44); ++i) {
        const auto ph = word(28)+32*i;
        if (word(ph)==1) std::memcpy(g_ram+word(ph+8),elf.data()+word(ph+4),word(ph+16));
    }
    constexpr unsigned output=0x1200000, stack=0x1f00000;
    constexpr unsigned callbacks[]{0x135644,0x13578c,0x13584c,0x1358a8,
                                    0x135958,0x1359f4,0x135ac0,0x135b4c};
    constexpr std::uint8_t edges[]{0,1,7,13,14,15,31,32,63,64,95,96,127,128,224,255};
    std::uint64_t cases=0;
    const auto compare = [&](unsigned callback,Color input,unsigned gp) {
        Cpu cpu{};
        cpu.pc=callback; cpu.budget=100000;
        cpu.r[4].w[0]=output; cpu.r[5].w[0]=1;
        cpu.r[28].w[0]=gp; cpu.r[29].w[0]=stack; cpu.r[31].w[0]=0xdead0000;
        std::memcpy(g_ram+output,input.data(),4);
        original(cpu);
        Color expected{};
        std::memcpy(expected.data(),g_ram+output,4);
        std::array<std::uint8_t,32> untouched{};
        std::memcpy(untouched.data(),g_ram+output-8,untouched.size());
        const auto actual=at1_native_fog::shade(callback,input,gp);
        if (!actual || *actual!=expected || (*actual)[3]!=input[3] ||
            std::memcmp(untouched.data(),g_ram+output-8,untouched.size())) {
            std::cerr << "callback=" << std::hex << callback << " input=";
            for (const auto c:input) std::cerr << unsigned(c) << ',';
            std::cerr << " expected=";
            for (const auto c:expected) std::cerr << unsigned(c) << ',';
            if (actual) { std::cerr << " actual="; for (const auto c:*actual) std::cerr << unsigned(c) << ','; }
            throw std::runtime_error("native fog differs from original AOT");
        }
        ++cases;
    };
    std::mt19937 random(0x135644);
    for (unsigned variant=0; variant<3; ++variant) {
        const unsigned gp=variant==2 ? 0x700000u : 0xa7ea70u;
        if (variant) {
            for (unsigned i=0; i<7; ++i) g_ram[gp-31184+i]=std::uint8_t(random());
            for (unsigned i=0; i<3; ++i)
                st32(0x58ebac+4*i,variant==1 ? (i==0 ? 0u : i==1 ? 192u : 512u) : random());
        }
        for (const auto callback:callbacks) {
            compare(callback,{},gp);
            compare(callback,{0,0,0,255},gp);
            for (const auto r:edges) for (const auto g:edges) for (const auto b:edges)
                compare(callback,{r,g,b,static_cast<std::uint8_t>((r+3*g+7*b)&255)},gp);
            for (unsigned i=0; i<256; ++i)
                compare(callback,{std::uint8_t(random()),std::uint8_t(random()),
                                  std::uint8_t(random()),std::uint8_t(random())},gp);
        }
    }
    const Color input{1,2,3,4};
    if (at1_native_fog::shade(0,input)!=input || at1_native_fog::shade(0x135bdc,input) ||
        at1_native_fog::shade(0x135bdc,{1,2,3,255}) || at1_native_fog::shade(0xdeadbeef,input) ||
        at1_native_fog::shade(0x135644,input,1))
        throw std::runtime_error("unknown callback or invalid palette ownership accepted");
    std::cout << "all 8 source callbacks match: " << cases << " colors; fog byte and source memory preserved\n";
    return 0;
} catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; } }
