#include "at1_save_phase_art.hpp"
#include <cassert>
#include <fstream>

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{};
}
namespace art=ps2::at1_save_phase_art;
using namespace ps2;

int main(int argc,char **argv) {
    assert(argc==2);
    // The input is a valid localization package; no proprietary pixels.
    std::vector<std::uint8_t> data{'A','T','1','S','A','V','B','1'};
    const auto append=[&](std::uint64_t value,unsigned n) {
        while(n--) {data.push_back(std::uint8_t(value));value>>=8;}
    };
    for(auto field:{art::width,art::height,art::x0,art::y0,art::x1,art::y1})append(field,2);
    for(unsigned i=0;i<3;++i) {
        append(6+i,4);append(1,4);append(5,4);append(art::guard[i],8);
        append(0x4433220000,5);
    }
    append(ps2::crc32(data),4);
    std::ofstream out(argv[1],std::ios::binary);
    out.write(reinterpret_cast<const char *>(data.data()),data.size());
    out.close();
    assert(out && os::set_env("PS2_AT1_SAVE_BG_LOCALE",argv[1]));

    constexpr unsigned stack=0x100000,backing=0x1000000,rgb=backing+0x6b640;
    constexpr unsigned unrelated=0x1e00000;
    Cpu c{};
    c.r[31].w[0]=0x134248;
    c.r[29].w[0]=stack;
    c.r[23].w[0]=rgb;
    const auto store=[](unsigned address,unsigned value) {
        for(unsigned i=0;i<4;++i)g_ram[address+i]=std::uint8_t(value>>(8*i));
    };
    bool late=false;
    const auto later=[&] {
        late=false;
        return defer_ram_write(unrelated,1,[&](std::uint8_t *p){late=true;*p=31;});
    };
    const auto rejected=later();
    art::before_pack(c); // mismatched return chain
    assert(!late);
    ram_observe_through(rejected);
    assert(late);

    store(stack+80,0x134b98);
    store(stack+104,0x134c94);
    store(stack+128,0x30bfcc);
    store(0xc3ee20,6);
    store(0xc3ee24,6);
    store(0xa7d628,art::width);
    store(0xa7d62c,art::height);
    store(0xa7d630,1);
    store(0x58e058,backing);

    bool pixel=false;
    const auto far_end=rgb+art::bytes-4;
    defer_ram_write(far_end,1,[&](std::uint8_t *p){pixel=true;*p=109;});
    const auto matched=later();
    art::before_pack(c);
    // Even the last macroblock is needed for the full-frame guard, but
    // unrelated later writes are not. Wrong stock pixels cannot be edited.
    assert(pixel && g_ram[far_end]==109 && !late);
    assert(g_ram[rgb+art::offset(art::x0,art::y0)]==0);
    ram_observe_through(matched);
    assert(late);
}
