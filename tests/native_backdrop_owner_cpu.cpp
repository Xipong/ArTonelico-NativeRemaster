// Actual constructor, offset setter and double-buffer packer versus native
// owners. SDK DMA boundaries copy their real inputs; the RGB conversion and
// all caller backdrop_state machines execute the pinned original AOT.
#include "at1_backdrop_source.hpp"
#include "at1_ui_screen.hpp"
#include "ps2/generated.hpp"
#include "ps2/mmi.hpp"
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <vector>

using namespace ps2;
namespace source=ps2::at1_backdrop_source;
namespace layout=at1::backdrop;
namespace {
constexpr unsigned base=0x1000000,stack=0x1e00000,backdrop_state=0xc3ee20,ret=0xee0000,kMaxDepth=32;
constexpr unsigned decoded=layout::width*layout::height*4,allocation=0x255640;
bool native_execution{};
unsigned checks{},cpu_allocations{},cpu_releases{},legacy_allocations{},legacy_releases{},
         legacy_envelopes{},legacy_chains{},dma_reads{},dma_writes{},dma_waits{},retirements{};
std::vector<screen_source::Draw> draws;
std::vector<std::uint8_t> retail;
void check(bool value,const char *reason) {++checks;if(!value)throw std::runtime_error(reason);}
void completed(Cpu &c) {c.pc=c.r[31].w[0];}
Cpu cpu() {
    Cpu c{};c.budget=100'000'000;c.r[29].w[0]=stack;c.r[31].w[0]=ret;
    for(unsigned n=16;n<=23;++n)c.r[n].d[0]=0x1234000000000000ull+n;
    c.r[30].d[0]=0x314100000000001eull;return c;
}
void returned(const Cpu &c) {
    check(c.pc==ret && c.r[31].w[0]==ret && c.r[29].w[0]==stack,"owner return ABI");
    for(unsigned n=16;n<=23;++n)check(c.r[n].d[0]==0x1234000000000000ull+n,"callee-saved GPR");
    check(c.r[30].d[0]==0x314100000000001eull,"callee-saved frame pointer");
}
void retirement(Cpu &,std::uint64_t object) {
    check(native_execution && object==layout::descriptor,"native backdrop image retirement");++retirements;
}
void legacy_chain(Cpu &c) {check(!native_execution,"native constructor generated IMAGE chains");++legacy_chains;completed(c);}
void unit_0000(Cpu &c,unsigned entry,unsigned) {
    check(!native_execution,"native backdrop allocated graphics memory");
    if(entry==124){check(c.r[4].w[0]==1 && c.r[5].w[0]==320,"legacy band allocation");++legacy_allocations;c.r[2].w[0]=0x3000;}
    else {check(entry==135 && c.r[4].w[0]==0x3000 && c.r[5].w[0]==1,"legacy band release");++legacy_releases;}
    completed(c);
}
void unit_0001(Cpu &c,unsigned entry,unsigned) {
    if(entry==154){check(c.r[4].w[0]==allocation,"CPU backdrop backing allocation size");++cpu_allocations;c.r[2].w[0]=base;}
    else {check(entry==156,"native owner called packet drain");++cpu_releases;}
    completed(c);
}
void unit_0003(Cpu &,unsigned,unsigned) {check(false,"native backdrop entered image residency/eviction");}
void unit_00B5(Cpu &c,unsigned entry,unsigned) {
    check(entry==158 && c.r[4].w[0]==base && c.r[5].w[0]==0 && c.r[6].w[0]==allocation,"CPU backing initialization");
    std::memset(PS2_RAM+base,0,allocation);c.r[2].w[0]=base;completed(c);
}
void unit_008F(Cpu &c,unsigned entry,unsigned) {
    check(!native_execution,"native backdrop entered retired SDK transport");
    if(entry==149){++legacy_envelopes;std::memset(PS2_RAM+c.r[4].w[0],0xcc,80);}
    else if(entry==230){check(c.r[4].w[0]==8 || c.r[4].w[0]==9,"source scratch DMA channel");c.r[2].w[0]=0x1d00000+c.r[4].w[0]*256;}
    else if(entry==239 || entry==247) {
        const auto channel=c.r[4].w[0],address=ram_address::offset(c.r[5].w[0]),bytes=c.r[6].w[0]*16;
        const auto scratch=ld32(channel+128)&0x3fff;
        check(address<=kRamSize-bytes && scratch<=kScratchpadSize-bytes,"source DMA bounds");
        if(entry==239){++dma_reads;std::memcpy(g_spr+scratch,PS2_RAM+address,bytes);}
        else {++dma_writes;std::memcpy(PS2_RAM+address,g_spr+scratch,bytes);}
    } else {check(entry==253 || entry==132,"unexpected source SDK boundary");++dma_waits;}
    completed(c);
}
}

// Wide placement is a separate observer boundary. Capture the production
// source Draw before placement so the exact descriptor/record values are visible.
namespace ps2::at1_widescreen {
struct Observer {
    void screen_draw(Cpu &,unsigned record,unsigned kind,const screen_source::Draw &) {
        check(kind==7 && record>=backdrop_state+32 && record<backdrop_state+32+14*96,"backdrop record observer");
    }
    void submit_screen(Cpu &,const screen_source::Draw &draw) {draws.push_back(draw);}
};
Observer &session() {static Observer observer;return observer;}
}
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize],g_spr[kScratchpadSize];

std::uint64_t frame_count() {return 1;}
bool preempt(Cpu &) {throw std::runtime_error("unexpected source yield");}
void dispatch(Cpu &,unsigned,unsigned) {throw std::runtime_error("unexpected source dispatch");}
void breakpoint(Cpu &,unsigned) {throw std::runtime_error("source arithmetic trap");}
#define LOAD(N,T) T slow_ld##N(std::uint32_t) {throw std::runtime_error("foreign source read");}
#define STORE(N,T) void slow_st##N(std::uint32_t,T) {throw std::runtime_error("foreign source write");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(std::uint32_t,Reg128 &) {throw std::runtime_error("foreign vector read");}
void slow_st128(std::uint32_t,const Reg128 &) {throw std::runtime_error("foreign vector write");}
#undef LOAD
#undef STORE
}
namespace {
#include "backdrop_owner_authors.inc"
struct Result {
    std::array<std::uint8_t,14*96> records;
    std::array<unsigned,7> descriptor;
    std::uint64_t policy{};
    std::vector<std::uint8_t> packed;
    bool operator==(const Result &)const=default;
};
Result run(bool native,unsigned x,unsigned y,unsigned seed) {
    native_execution=native;draws.clear();
    cpu_allocations=cpu_releases=legacy_allocations=legacy_releases=legacy_envelopes=legacy_chains=0;
    dma_reads=dma_writes=dma_waits=retirements=0;
    std::memset(g_ram,0,kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
    std::memcpy(g_ram+0x100000,retail.data()+0x1000,9938616);
    source_memory_revision::replace_ram(g_ram);
    std::memset(g_ram+layout::descriptor,0xa5,320);
    std::memset(g_ram+backdrop_state+32,0xc3,14*96);
    st32(0x58e058,0);st32(0x58e05c,~0u);st32(backdrop_state,6);st32(backdrop_state+4,6);
    st32(backdrop_state+20,x);st32(backdrop_state+24,y);
    at1_tim2_transfer::retire=retirement;
    auto c=cpu();
    (native?native::unit_000C:original::unit_000C)(c,317,0);returned(c);
    check(cpu_allocations==1 && ld32(0x58e058)==base,"CPU backing owner was lost");
    c=cpu();(native?native::unit_000C:original::unit_000C)(c,317,0);returned(c);
    check(cpu_allocations==1,"resident backdrop backing was allocated twice");
    c=cpu();c.r[4].w[0]=x+11;c.r[5].w[0]=y-7;
    (native?native::unit_000D:original::unit_000D)(c,95,0);returned(c);
    check(ld32(backdrop_state+20)==x+11 && ld32(backdrop_state+24)==y-7,"offset source setter");
    Result result;std::memcpy(result.records.data(),g_ram+backdrop_state+32,result.records.size());
    const unsigned fields[]{8,10,16,18,20,22,24};
    for(unsigned i=0;i<7;++i)result.descriptor[i]=ld16(layout::descriptor+fields[i]);
    result.policy=ld64(layout::descriptor+32)&~((1ull<<20)-1);
    if(native) {
        check(!legacy_allocations && !legacy_envelopes && !legacy_chains,"native constructor retained old transport");
        check(ld32(layout::descriptor)==0xa5a5a5a5 && ld64(layout::descriptor+112)==0xa5a5a5a5a5a5a5a5ull,
              "native constructor changed retired residency/envelope bytes");
        for(unsigned band=0;band<14;++band) {
            c=cpu();c.r[4].w[0]=layout::display;c.r[5].w[0]=backdrop_state+32+band*96;
            native::unit_0004(c,119,0);returned(c);
            const auto &draw=draws.back();
            check(draw.count==2 && draw.textured && draw.texture.image.object==layout::descriptor &&
                  draw.texture.tex0==result.policy,"backdrop draw image owner and policy");
            for(unsigned point=0;point<2;++point) {
                const auto at=backdrop_state+32+band*96+point*32;
                const auto &v=draw.vertices[point];
                check(v.x==(ld32(at+32)&65535) && v.y==(ld32(at+36)&65535) && !v.z &&
                      v.u==(ld32(at+16)&16383) && v.v==(ld32(at+20)&16383) && v.rgba==0x80808080,
                      "backdrop source record values changed");
            }
        }
        check(draws.size()==14,"backdrop draw count");
    } else check(legacy_allocations==1 && legacy_envelopes==2 && legacy_chains==1,"original source boundaries");
    const auto address=base+layout::current_offset;
    std::vector<std::uint8_t> before(decoded);
    for(unsigned i=0;i<decoded;++i)before[i]=std::uint8_t((i*37u)^(i>>7)^seed);
    std::memcpy(g_ram+address,before.data(),before.size());
    constexpr unsigned separate=kRamSize-32;
    unsigned required=0,later=0;
    if(native) {
        defer_ram_write(address+1,1,[&](std::uint8_t *out) {*out=before[1];++required;});
        defer_ram_write(separate,1,[&](std::uint8_t *out) {*out=0x5a;++later;});
    }
    c=cpu();c.r[4].w[0]=address;(native?native::unit_000D:original::unit_000D)(c,22,0);returned(c);
    if(native) {
        check(required==1 && later==0,"RGB pack observed unrelated GPU bytes");
        check(ld8(separate)==0x5a && later==1,"RGB pack lost the later deferred write");
    }
    result.packed.assign(g_ram+address,g_ram+address+decoded);
    for(unsigned i=0;i<layout::width*layout::height;++i)
        for(unsigned channel=0;channel<3;++channel)
            check(result.packed[i*3+channel]==before[i*4+channel],"source RGB compaction bytes");
    check(std::equal(before.begin()+layout::rgb_bytes,before.end(),result.packed.begin()+layout::rgb_bytes),
          "RGB compaction changed unused decoded tail");
    check(dma_reads==(native?0u:1120u) && dma_writes==(native?0u:1120u),"source scratch staging count");
    c=cpu();(native?native::unit_000C:original::unit_000C)(c,322,0);returned(c);
    check(cpu_releases==1 && !ld32(0x58e058) && ld32(backdrop_state)==~0u && ld32(backdrop_state+4)==~0u,"CPU release/selector backdrop_state");
    check(retirements==(native?1u:0u) && legacy_releases==(native?0u:1u),"native image lifetime release");
    c=cpu();(native?native::unit_000C:original::unit_000C)(c,322,0);returned(c);
    check(cpu_releases==1 && retirements==(native?1u:0u),"empty backdrop released twice");
    return result;
}
}

int main(int argc,char **argv)try {
    check(argc==2,"retail ELF required");std::ifstream input(argv[1],std::ios::binary);
    retail={std::istreambuf_iterator<char>(input),{}};check(retail.size()==9974324,"retail ELF size");
    for(const auto xy:std::array{std::array{0u,0u},std::array{11u,7u},std::array{~0u,0xfffffff0u},std::array{0x7fffffffu,0x80000000u}}) {
        const auto original_result=run(false,xy[0],xy[1],xy[0]^xy[1]);
        const auto native_result=run(true,xy[0],xy[1],xy[0]^xy[1]);
        check(original_result==native_result,"native owner differs from retail descriptor/records/packed image");
    }
    const auto before=std::vector<std::uint8_t>(g_ram+base+layout::current_offset,g_ram+base+layout::current_offset+decoded);
    st32(0x58e058,base);st32(0x13520c,ld32(0x13520c)^4);
    auto c=cpu();c.r[4].w[0]=base+layout::current_offset;
    bool refused=false;try{native::unit_000D(c,22,0);}catch(const std::runtime_error &){refused=true;}
    check(refused && std::equal(before.begin(),before.end(),g_ram+base+layout::current_offset),"changed pack source emitted output");
    std::printf("PASS backdrop owners: 4 lifecycles, 8 full RGB packs, 56 owned draws, %u checks\n",checks);
}catch(const std::exception &error){std::fprintf(stderr,"FAIL %s\n",error.what());return 1;}
