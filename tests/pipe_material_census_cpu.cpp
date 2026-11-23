// The real retail parser, 56/0/5 script producer, ring pop/dispatch, and FX
// commit are included below. The allocator, memory copy and GPU leafs are
// controlled external boundaries. No GS setup/addresses participate.
#include "at1_native_effect_assets.hpp"
#include "at1_pipe_material_census.hpp"
#include "ps2/generated.hpp"
#include "ps2/mmi.hpp"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on{};
std::uint32_t g_watch_base{}, g_watch_end{};
std::uint64_t ee_frame = 31443;
std::uint64_t frame_count() { return ee_frame; }
void watch_hit(std::uint32_t, std::uint32_t, const char *) { std::abort(); }
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { std::abort(); }
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { std::abort(); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
#undef LOAD
#undef STORE
void slow_ld128(std::uint32_t, Reg128 &) { std::abort(); }
void slow_st128(std::uint32_t, const Reg128 &) { std::abort(); }
bool preempt(Cpu &) { std::abort(); }
void breakpoint(Cpu &, std::uint32_t) { std::abort(); }
void dispatch(Cpu &, std::uint32_t, std::uint32_t) { throw std::logic_error("unexpected external table dispatch"); }
}
using namespace ps2;
namespace census_test = ps2::at1_pipe_material_census;
using Bytes = std::vector<std::uint8_t>;
constexpr unsigned owner = 0x1700000, ring = owner + census_test::source_layout;
constexpr unsigned world = 0x1800000, fx = world + census_test::fx_layout, sp = 0x1e00000, done = 0x123456;
constexpr unsigned raw1 = 0x1100000, raw3 = 0x1600000, copy1 = 0x1900000;

void external(Cpu &c, unsigned pc) {
    switch (pc) {
    case 0x100388: // retail parser's private copy allocation
        assert(c.r[4].w[0] == 16 && c.r[5].w[0] == census_test::tim_size);
        c.r[2].d[0] = copy1;
        break;
    case 0x3d5acc:
        assert(c.r[6].w[0] == census_test::tim_size);
        std::memcpy(g_ram+(c.r[4].w[0]&0x1ffffff), g_ram+(c.r[5].w[0]&0x1ffffff), census_test::tim_size);
        break;
    case 0x3d5b7c: // descriptor table reset
        assert(c.r[4].w[0] == census_test::descriptors && c.r[5].w[0] == 0);
        std::memset(g_ram+c.r[4].w[0], 0, c.r[6].w[0]);
        break;
    case 0x10c8d4: // legacy VRAM release clears readiness
        st16(c.r[16].w[0]+0x52, 0);
        break;
    case 0x1003c0: // parser-owned copy released, asset authorization already retired
        assert(c.r[4].w[0] == copy1);
        std::memset(g_ram+copy1, 0xcc, census_test::tim_size);
        break;
    case 0x343360: case 0x109c24: case 0x109e94: case 0x10a234: break;
    default: throw std::logic_error("unselected external original call " + std::to_string(pc));
    }
    c.pc = c.r[31].w[0];
}
#include "pipe_census_slices.inc"

Bytes read(const char *path) {
    std::ifstream in(path, std::ios::binary);
    assert(in);
    return {std::istreambuf_iterator<char>(in), {}};
}
void load_elf(const Bytes &elf) {
    const auto word = [&](unsigned i) { return ps2::load<std::uint32_t>(elf.data()+i); };
    const auto half = [&](unsigned i) { return ps2::load<std::uint16_t>(elf.data()+i); };
    for (unsigned i=0; i<half(44); ++i) {
        const auto p = word(28) + i*half(42);
        if (word(p)!=1) continue; // PT_LOAD
        const auto off=word(p+4), addr=word(p+8), n=word(p+16);
        assert(off+n<=elf.size() && addr+n<=kRamSize);
        std::memcpy(g_ram+addr, elf.data()+off, n);
    }
}
Cpu cpu(unsigned a0) {
    Cpu c{};
    c.r[4].d[0]=a0;
    c.r[29].d[0]=sp;
    c.r[31].d[0]=done;
    c.budget=100000;
    return c;
}
void acquire(unsigned id, const Bytes &bytes) {
    assert(bytes.size()==census_test::tim_size);
    const auto src = id==263 ? raw1 : raw3;
    const auto d = census_test::descriptor(*census_test::identify(id));
    std::copy(bytes.begin(),bytes.end(),g_ram+src);
    st32(sp,census_test::tim_size);
    auto c=cpu(src);
    c.r[5].d[0]=d;
    c.r[6].d[0]=3;
    // Exercise both verified input contracts. Reference zero is legal on the
    // named path; the pack acquisition increments it before the TIM2 parser.
    if (id==263) {
        c.r[17].d[0]=d; c.r[18].d[0]=src; c.r[31].d[0]=0x10cafc;
    } else {
        c.r[16].d[0]=d; c.r[17].d[0]=src; c.r[31].d[0]=0x19edf4;
        st16(d+0x50,1);
    }
    unit_0003(c,153,0);
    assert(c.r[2].d[0]==1 && c.pc==c.r[31].w[0] && c.r[29].d[0]==sp &&
           ld16(d+0x52)==1 && ld32(d+0x54)==(id==263 ? copy1 : raw3));
    if (id==263) std::memset(g_ram+src,0xee,bytes.size());
}
void release(unsigned id) {
    auto c=cpu(id);
    unit_0003(c,125,0);
    assert(c.pc==done);
}
void produce(unsigned id, unsigned index) {
    // A pre-existing head delays this authored command until the actual pop.
    // Put it at both sides of the ring wrap in different witnesses.
    st32(ring+4800,1);
    st32(ring+4808,(index+59)%60);
    st32(ring+4812,index);
    auto c=cpu(0);
    c.r[18].d[0]=owner; c.r[20].d[0]=0x13570246;
    c.f[20]=0x3f100001; c.f[21]=0x40102030; c.f[22]=0x41414141; c.f[23]=0x3f800000;
    if (id==263) unit_007E(c,367,0); else unit_007F(c,id==265 ? 12 : 2,0);
    assert(c.pc==0x2fc3d0 && c.r[29].d[0]==sp);
    const auto p=ring+index*census_test::record_size;
    assert(ld16(p)==56 && ld16(p+2)==0 && ld16(p+4)==5 && ld16(p+6)==id);
    assert(ld32(ring+4800)==2 && ld32(ring+4812)==(index+1)%60);
}
void drain(unsigned id, unsigned fx_index, bool adjusted=false) {
    st32(fx+4000,1); st32(fx+4008,fx_index);
    auto c=cpu(owner);
    unit_003A(c,485,0);
    assert(c.pc==done && c.r[29].d[0]==sp);
    const auto q=fx+fx_index*census_test::record_size;
    assert(ld32(ring+4800)==0 && ld32(fx+4000)==2 && ld32(fx+4008)==(fx_index+1)%50);
    assert(ld16(q)==0 && ld16(q+2)==5 && ld16(q+4)==id && ld16(q+6)==4 && ld16(q+8)==4);
    assert(ld32(q+16)==owner && ld32(q+20)==0x13570246);
    assert(ld32(q+48)==(adjusted ? 0x41414140 : 0x41414141) && ld32(q+52)==0x3f100001);
    const auto digest=census_test::census::hex(census_test::census::sha256({g_ram+q,census_test::record_size}));
    std::puts(digest.data());
}
int main(int argc,char **argv) {
    assert(argc==4);
    load_elf(read(argv[1]));
    st32(0xad0000-10648,0x1500000); // exercise copy and retained allocation arms
    st32(census_test::fx_owner,world);
    const auto one=read(argv[2]), three=read(argv[3]);
    acquire(263,one); acquire(265,three);
    ee_frame=33145; produce(263,0); ee_frame=33151; drain(263,49);
    ee_frame=33145; produce(265,59); ee_frame=33151; drain(265,0);
    produce(262,0); drain(262,0); // actual adjacent 56/0/5 caller, same FX writer
    produce(263,0); release(263); acquire(263,one); drain(263,0); // same bytes, new generation
    produce(265,0); g_ram[raw3+0x4040]^=1; drain(265,0); g_ram[raw3+0x4040]^=1;
    produce(263,0); st32(ring+48,0x41414140); drain(263,1,true);
    produce(263,0); release(263); drain(263,0);
    acquire(263,one); produce(263,0); drain(263,0);
    produce(265,0);
    auto c=cpu(0); unit_0003(c,45,0); assert(c.pc==done);
    drain(265,0);
}
