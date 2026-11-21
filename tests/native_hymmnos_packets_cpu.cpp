// The fixture runs the pinned producer's GIF writer twice, with and without
// the source transform. VRAM/cache-control callees are not simulated.
#include "ps2/generated.hpp"
#include <array>
#include <cassert>
#include <fstream>
#include <iostream>
#include <string_view>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize], g_spr[kScratchpadSize];
bool g_watch_on=false;
std::uint32_t g_watch_base=0, g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*){std::abort();}
std::uint8_t slow_ld8(std::uint32_t){std::abort();}
std::uint16_t slow_ld16(std::uint32_t){std::abort();}
std::uint32_t slow_ld32(std::uint32_t){std::abort();}
std::uint64_t slow_ld64(std::uint32_t){std::abort();}
void slow_st8(std::uint32_t,std::uint8_t){std::abort();}
void slow_st16(std::uint32_t,std::uint16_t){std::abort();}
void slow_st32(std::uint32_t,std::uint32_t){std::abort();}
void slow_st64(std::uint32_t,std::uint64_t){std::abort();}
bool preempt(Cpu &){std::abort();}
}

namespace gen {
using namespace ps2;
void unit_0001(Cpu&, std::uint32_t, std::uint32_t) { std::abort(); }
void unit_0003(Cpu &c, std::uint32_t entry, std::uint32_t) {
    assert(entry==92u); // Bind the original requested slot at the cache boundary.
    assert(c.r[5].w[0]==14u || c.r[5].w[0]==15u);
    c.pc=c.r[31].w[0];
}
void unit_00B4(Cpu &c, std::uint32_t entry, std::uint32_t) {
    assert(entry == 132u);
    c.r[2].w[0] = fp::cvt_w_s(c.f[12]); // Float-to-integer callee boundary.
    c.pc = c.r[31].w[0];
}
#include "hymmnos_packet_slices.hpp"
}

using namespace ps2;
constexpr unsigned glyphs=0x40e678, stack=0x1700000, ctx=0x1710000, packets=0x1720000;
constexpr unsigned textures=0xadeae0;
using Quad=std::array<std::uint64_t,4>;
struct Output {
    std::vector<unsigned> counts, slots;
    std::vector<Quad> quads;
};

Output draw(void (*writer)(Cpu&), std::string_view text, unsigned caller, unsigned inner=0x119a88) {
    st32(ctx,packets); st32(ctx+48,0);
    st32(stack+4216,inner); st32(stack+4224,caller);
    unsigned i=0;
    for (unsigned char ch:text) {
        unsigned index=10; // the original ' ' / non-alphanumeric placeholder
        if (ch>='0'&&ch<='9') index=ch-'0';
        if (ch>='A'&&ch<='Z') index=11+ch-'A';
        if (ch>='a'&&ch<='z') index=37+ch-'a';
        auto rec=stack+16*i;
        st32(rec, glyphs+20*index); st16(rec+8,20+13*i); st16(rec+10,32); st8(rec+12,128);
        ++i;
    }
    st32(stack+4128,0x00808080);
    Cpu c{};
    c.budget=100000;
    c.r[13].w[0]=text.size(); c.r[22].w[0]=ctx; c.r[29].w[0]=stack;
    writer(c);
    assert(ld32(stack+4120)==0 && c.r[23].w[0]==text.size());
    assert(c.r[29].w[0]==stack && c.r[22].w[0]==ctx);
    Output out;
    unsigned actual_words=0;
    for (auto p=packets;p<ld32(ctx);) {
        assert(ld64(p+16)==342 && ld64(p+56)==21331);
        auto tex=ld64(p+24);
        assert(tex==0xe or tex==0xf);
        auto count=ld64(p+48)&0x7fff;
        assert(count>0 && count<=254);
        actual_words+=4+2*count;
        out.counts.push_back(count);
        for (unsigned j=0;j<count;++j) {
            out.slots.push_back(tex);
            auto q=p+64+32*j;
            out.quads.push_back({ld64(q),ld64(q+8),ld64(q+16),ld64(q+24)});
        }
        p+=64+32*count;
        assert(p<=ld32(ctx));
    }
    assert(out.slots.size()==text.size() && ld32(ctx+48)==actual_words);
    return out;
}

int main(int argc,char **argv) {
    assert(argc==2);
    std::ifstream elf(argv[1],std::ios::binary);
    elf.seekg(glyphs-0xff000);
    assert(elf.read(reinterpret_cast<char*>(g_ram+glyphs),63*20));
    for (unsigned slot:{14u,15u}) {
        auto desc=textures+slot*320;
        st32(desc,0xffffffff); // cached optional side-effect call
        st16(desc+16,0);
        st64(desc+32,slot); // distinguish texture identity in the real GIF words
    }
    st32(0xa76d54,0x3f800000); st32(0xa76d58,0x3f800000);
    const auto check=[&](std::string_view text, std::vector<unsigned> counts) {
        auto old=draw(gen::legacy,text,0x133a2c);
        auto now=draw(gen::patched,text,0x133a2c);
        assert(old.counts==std::vector<unsigned>{unsigned(text.size())});
        assert(now.counts==counts && old.quads==now.quads);
        for (unsigned i=0;i<text.size();++i)
            assert(now.slots[i]==(text[i]>='a'&&text[i]<='z'?15u:14u));
        if (counts.size()>1) assert(old.slots!=now.slots);
        for (auto [outer,inner]:{std::pair{0x11a8f4u,0x119a88u},std::pair{0x133a2cu,0x119a00u}}) {
            auto foreign=draw(gen::patched,text,outer,inner);
            assert(foreign.counts==old.counts && foreign.slots==old.slots && foreign.quads==old.quads);
        }
    };
    check("Was I ga enter px058-359-6002 flip mea.",{1,2,3,2,1,5,1,2,13,4,1,3,1});
    check("az2Bzz",{2,2,2}); // Lowercase first must not lose the digit.
    check("ABC123",{6});
    check("abc",{3});
    std::cout<<"RED: legacy mixed slots; GREEN: per-atlas ordered GIF runs, identical UV/XYZ; foreign and single-atlas unchanged\n";
}
