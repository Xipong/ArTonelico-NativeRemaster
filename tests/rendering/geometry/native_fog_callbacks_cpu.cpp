#include "at1_qmap_atlas.hpp"
#include "ps2/generated.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>

namespace ps2 {
std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool preempt(Cpu &) { std::abort(); }
void breakpoint(Cpu &, std::uint32_t) { std::abort(); }
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { std::abort(); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { std::abort(); }
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
}

#include "native_fog_original.inc"

namespace ps2 {
void dispatch(Cpu &c, unsigned, unsigned) { original(c); }
}

int main(int argc, char **argv) { try {
    using namespace ps2;
    using Color = std::array<std::uint8_t,4>;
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
    // Per-callback output fingerprints captured from the independently checked
    // retail RGB filters, including the floating-point and signed gain cases.
    constexpr std::array<std::uint64_t,8> reference{{
        0xcb65e6240142eef0ull, 0x7295e87d6505852dull, 0xc473a4d3e156148eull, 0xbd84f1c8e95ce1c1ull,
        0x3f5038814a89663cull, 0x10cf2a0791d26a6cull, 0x56b829e8fd6403d3ull, 0x0f14596b8b4dec63ull}};
    std::array<std::uint64_t,8> hashes;
    hashes.fill(14695981039346656037ull);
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
        Cpu caller{};
        caller.budget=100000;
        caller.r[28].w[0]=gp; caller.r[29].w[0]=stack;
        caller.r[31].d[0]=0x12345678abcdeff0ull;
        const auto actual=std::bit_cast<Color>(at1_qmap_atlas::apply_room_fog_callback(
            caller,callback,std::bit_cast<unsigned>(input),0));
        if (actual!=expected || actual[3]!=input[3] || caller.budget!=cpu.budget ||
            caller.fcr31!=cpu.fcr31 || caller.r[29].w[0]!=stack || caller.r[31].d[0]!=0x12345678abcdeff0ull) {
            std::cerr << "Qmap fog callback " << std::hex << callback << " input " << std::bit_cast<unsigned>(input)
                      << " expected " << std::bit_cast<unsigned>(expected) << " got " << std::bit_cast<unsigned>(actual) << '\n';
            throw std::runtime_error("Qmap fog callback differs from retail execution");
        }
        auto &hash=hashes[std::find(std::begin(callbacks),std::end(callbacks),callback)-std::begin(callbacks)];
        for (auto channel:actual) hash=(hash^channel)*1099511628211ull;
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
    if (hashes!=reference) throw std::runtime_error("retail fog filter output changed");
    std::cout << "all 8 source callbacks match: " << cases << " colors; fog byte, budget, FPU flags, stack and return address preserved\n";
    return 0;
} catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; } }
