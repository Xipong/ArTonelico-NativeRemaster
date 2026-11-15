// Runs exact bounded AOT slices emitted from source by acceptance.py.
// File/IOP/server boundaries are explicit spies, NOT replacement audio proof.
#include "ps2/generated.hpp"
#include "at1_native_music.hpp"
#include "units.hpp"
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <vector>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}; std::uint8_t g_spr[kScratchpadSize]{};
bool g_watch_on=false; std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*) { throw std::runtime_error("watch unexpected"); }
bool preempt(Cpu &) { throw std::runtime_error("preemption unexpected"); }
void bad_entry(Cpu &,std::uint32_t) { throw std::runtime_error("bad entry"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("MMIO unexpected"); }
std::uint16_t slow_ld16(std::uint32_t) { throw std::runtime_error("MMIO unexpected"); }
std::uint8_t slow_ld8(std::uint32_t) { throw std::runtime_error("MMIO unexpected"); }
std::uint64_t slow_ld64(std::uint32_t) { throw std::runtime_error("MMIO unexpected"); }
void slow_st32(std::uint32_t,std::uint32_t) { throw std::runtime_error("MMIO unexpected"); }
void slow_st64(std::uint32_t,std::uint64_t) { throw std::runtime_error("MMIO unexpected"); }
}
namespace {
std::array<std::uint32_t,3> play{}; unsigned starts{};
void expect(bool b,const char *s) { if(!b) throw std::runtime_error(s); }
}
namespace gen {
void unit_00A6(ps2::Cpu &c,std::uint32_t entry,std::uint32_t) {
    expect(entry==181 || entry==182,"only lock/unlock spy allowed"); c.pc=c.r[31].w[0];
}
void unit_00A8(ps2::Cpu &c,std::uint32_t entry,std::uint32_t) {
    expect(entry==34,"only file-server tick spy allowed"); c.pc=c.r[31].w[0];
}
void unit_00AA(ps2::Cpu &c,std::uint32_t entry,std::uint32_t) {
    expect(entry==325,"must be actual ADXT_StartAfs target");
    play={c.r[4].w[0],c.r[5].w[0],c.r[6].w[0]}; ++starts;
    c.pc=c.r[31].w[0];
}
}
#include "native_music_aot_slices.hpp"
std::uint64_t digest(const void *data,std::size_t n) {
    auto *p=static_cast<const std::uint8_t *>(data); std::uint64_t h=14695981039346656037ull;
    for (std::size_t i=0;i<n;++i) h=(h^p[i])*1099511628211ull;
    return h;
}
int main(int argc,char **argv) try {
    expect(argc==2,"actual ELF required");
    std::ifstream f(argv[1],std::ios::binary); std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});
    expect(elf.size()==9974324,"bounded ELF");
    std::memcpy(ps2::g_ram+0x100000,elf.data()+0x1000,0x97A6B8);
    constexpr std::uint32_t base=0x20000;
    for (unsigned i=0;i<4;++i) { ps2::st32(0xC40720+i*4,base+i*200); ps2::st32(0xC40730+i*12,0xffffffff); }
    ps2::at1_native_music::configure_trace(ps2::at1_native_music::retail_sha256);
    ps2::Cpu c{}; c.budget=10000; c.r[29].w[0]=0x1800000; c.r[31].w[0]=0x123456;
    std::uint64_t result=0;
    for (auto [archive,file]:std::array<std::array<unsigned,2>,3>{{{0,17},{1,7},{2,100}}}) {
        c.r[4].w[0]=archive; c.r[5].w[0]=file;
        gen::unit_0012(c,NATIVE_MUSIC_PLAY_ENTRY,0);
        expect(c.pc==0x123456 && play[1]==archive && play[2]==file,"actual producer ABI");
        if (!archive) {
            const auto slot=ps2::ld16(0x5910D0+file*2);
            expect(slot<2 && play[0]==base+slot*200,"actual STREAM slot lookup");
        } else expect(play[0]>=base+400 && play[0]<=base+600,"SSE/voice original slot selection");
        result^=digest(&c,sizeof c);
    }
    for (unsigned status: {0u,3u,5u,6u}) {
        ps2::st8(base+1,std::uint8_t(status)); c.r[4].w[0]=base;
        gen::unit_00A9(c,NATIVE_MUSIC_STAT_ENTRY,0);
        expect(c.r[2].w[0]==status && c.pc==0x123456,"actual CRI status ABI");
        result^=digest(&c,sizeof c);
    }
    ps2::at1_native_music::disable_trace();
    const auto stats=ps2::at1_native_music::trace_stats();
    std::cout<<"{\"starts\":"<<starts<<",\"cpu_digest\":"<<result<<",\"ram_digest\":"<<digest(ps2::g_ram,ps2::kRamSize)<<",\"events\":"<<stats.retained<<",\"dropped\":"<<stats.dropped<<"}\n";
} catch(const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
