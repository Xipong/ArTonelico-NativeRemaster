// Runs the authenticated New Game, event and scene-transition callsites, common
// capture, old-copy and SDK StoreImage. Only MMIO/library leaves and the GPU byte
// provider are test boundaries; each source retains its original continuation.
#include "at1_native_capture_source.hpp"
#include "ps2/generated.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace ng = ps2::gs::at1_new_game_transition;
using namespace ps2;
static constexpr unsigned base=0x200000, sp0=0x1e00000, saved=0x58e058;
static constexpr unsigned current=base+ng::current_offset, old=base+ng::old_offset;
static unsigned reads, setup_tags, writes, flips, qwc, madr, finishes;
static bool hold, deferred, fdr, busdir;
static std::uint64_t buf, pos, reg;
static unsigned direction;
static std::uint64_t checksum, mmio;
static Cpu *running;
static unsigned return_sp;
static std::array<std::uint64_t,7> saved_registers;

static void check(bool okay, const char *why) {
    if (!okay) { std::fprintf(stderr,"%s at tile %u\n",why,reads); std::exit(1); }
}
static std::uint8_t value(unsigned bank, unsigned x, unsigned y, unsigned channel) {
    return std::uint8_t((x*7)^(y*11)^(channel*31)^(bank?0x8a:0x02));
}
static void trace_write(unsigned address, std::uint64_t value) {
    mmio=(mmio*131+address)*131+value;
}
static void capture_continuation(unsigned frame) {
    if(reads)return;
    return_sp=frame+176;
    for(unsigned i=0;i<saved_registers.size();++i)saved_registers[i]=ld64(frame+112+8*i);
}
static void publish() {
    capture_continuation(running->r[29].w[0]+144);
    auto *dest = g_ram+madr;
    check(qwc==48 && madr==current+reads*768 && fdr && busdir,"ordered reverse DMA");
    const unsigned x=pos&0x7ff, y=(pos>>16)&0x7ff, bank=(buf&0x3fff)!=0;
    check(x==reads%40*16 && y==reads/40*16 && bank==unsigned(reads>=560),"per-tile bank or geometry changed");
    for (unsigned row=0;row<16;++row) for (unsigned col=0;col<16;++col) for (unsigned c=0;c<3;++c) {
        const auto byte=value(bank,x+col,y+row,c);
        *dest++=byte;
        checksum=checksum*33+byte;
    }
    if (++reads==560) running->budget=-1;
}

static bool native_capture(Cpu &,const at1::display_resources::CaptureTile &request,
                           std::span<std::uint8_t,ng::tile_bytes> destination) {
    capture_continuation(running->r[29].w[0]);
    check(request.valid(),"typed native capture request");
    const auto bank=unsigned(reads>=560);
    check(request.resources==ps2::at1_display_source::owner.current() &&
          request.color==request.resources->colors[bank] &&
          request.x==reads%40*16 && request.y==reads/40*16,"native per-tile source selection");
    unsigned offset=0;
    for(unsigned row=0;row<16;++row)for(unsigned col=0;col<16;++col)for(unsigned channel=0;channel<3;++channel) {
        const auto byte=value(bank,request.x+col,request.y+row,channel);
        destination[offset++]=byte;checksum=checksum*33+byte;
    }
    if(++reads==560)running->budget=-1;
    return true;
}

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize], g_spr[kScratchpadSize];
bool g_watch_on;
std::uint32_t g_watch_base, g_watch_end;
void watch_hit(std::uint32_t, std::uint32_t, const char *) { std::abort(); }
bool preempt(Cpu &c) { if (reads==560 && !flips) { ++flips; return true; } c.budget=1'000'000; return false; }
void dispatch(Cpu &, std::uint32_t, std::uint32_t) { check(false,"foreign dispatch"); }
std::uint8_t slow_ld8(std::uint32_t a) { std::fprintf(stderr,"ld8 %08x\n",a); std::abort(); }
std::uint32_t slow_ld32(std::uint32_t a) {
    if (a==0x10009000) {
        if (deferred) { deferred=false; publish(); }
        return 0;
    }
    std::fprintf(stderr,"ld32 %08x\n",a);
    std::abort();
}
std::uint64_t slow_ld64(std::uint32_t a) { check(a==0x12001000,"CSR select"); return 2; }
void slow_ld128(std::uint32_t a, Reg128 &) { std::fprintf(stderr,"ld128 %08x\n",a); std::abort(); }
void slow_st8(std::uint32_t a, std::uint8_t) { std::fprintf(stderr,"st8 %08x\n",a); std::abort(); }
void slow_st128(std::uint32_t a, const Reg128 &q) {
    check(a==0x10005000,"VIF FIFO cleanup"); ++finishes;
    trace_write(a,q.d[0]); trace_write(a+8,q.d[1]);
}
void slow_st64(std::uint32_t a,std::uint64_t v) {
    trace_write(a,v);
    if (a==0x12001000) { check(v==2,"CSR write"); return; }
    check(a==0x12001040 && v<=1,"BUSDIR sequence"); busdir=v!=0;
}
void slow_st32(std::uint32_t a, std::uint32_t v) {
    trace_write(a,v);
    ++writes;
    if (a==0x10009010) { madr=v; return; }
    if (a==0x10009020) { qwc=v; return; }
    if (a==0x10003c00) { fdr=v==0x800000; return; }
    check(a==0x10009000 && (v==0x101 || v==0x100),"unexpected DMA control");
    if (v==0x101) {
        check(qwc==7,"original StoreImage setup packet");
        buf=ld64(madr+32);pos=ld64(madr+48);reg=ld64(madr+64);direction=ld32(madr+96);
        ++setup_tags;
        return;
    }
    if (hold && reads==380) { deferred=true; return; }
    publish();
}
}

namespace gen {
void unit_000D(Cpu &,unsigned,unsigned);
void unit_0024(Cpu &,unsigned,unsigned);
void unit_006F(Cpu &,unsigned,unsigned);
void unit_0073(Cpu &,unsigned,unsigned);
void unit_0074(Cpu &,unsigned,unsigned);
void unit_008F(Cpu &,unsigned,unsigned);
// Synthetic leaves: cache flush, path readiness and VU mask control. The
// SDK's ordinary CSR/QWC/BUSDIR/CHCR stores all go through memory.hpp.
void unit_000C(Cpu &,unsigned,unsigned) { check(false,"unexpected allocation"); }
void unit_008B(Cpu &c,unsigned entry,unsigned) { check(entry==123,"cache flush"); c.pc=c.r[31].w[0]; }
void unit_0091(Cpu &,unsigned,unsigned) { check(false,"unexpected SDK reported error"); }
void unit_0090(Cpu &c,unsigned entry,unsigned) {
    check(entry==314 || entry==320 || entry==322,"SDK mask/path polling");
    c.r[2].d[0]=0;
    c.pc=c.r[31].w[0];
}
inline std::uint16_t entries_008F[4096]{};
#include "at1_new_game_readback_slice.inc"
}

int main(int argc,char **argv) {
    check(argc==3,"ARGS: NATIVE normal|hold|alternate|event|transition");
    const bool native=std::strtoul(argv[1],nullptr,10)!=0;
    const auto expected_setup=native?0u:1120u;
    const std::string_view mode(argv[2]);
    const bool alternate=mode=="alternate";
    hold=mode=="hold";
    st32(saved,base);
    std::memcpy(g_ram+0x134420,gen::native_capture_code,sizeof(gen::native_capture_code));
    ps2::source_memory_revision::replace_ram(g_ram);
    if(native) {
        ps2::at1_display_source::owner.initialize(ng::packet_owner,
            ps2::scene_source::world_epoch.load(),{640,448,at1::display_resources::ColorFormat::rgb8,
            at1::display_resources::DepthFormat::unsigned16},{640,448,true,false});
        ng::capture.store(native_capture);
    }
    st64(0xade670+96,0x140000ull); // FRAME table, display bank 0 in bit 0..8
    st64(0xade670+464,0x14008cull); // display bank 1 (140 pages)
    st32(0xa63f64,0x0033e594); // authenticated PSMCT24 SDK jump table slot
    gen::entries_008F[(0x0033e594-0x0033c000)>>2]=164;
    for (unsigned i=0;i<ng::rgb_bytes;++i) g_ram[current+i]=std::uint8_t(i*13+5);
    Cpu c{};
    c.r[29].w[0]=sp0;
    c.budget=1'000'000;
    running=&c;
    const auto capture_return = mode=="event" ? 0x1917d8u : mode=="transition" ? 0x2bef84u : 0x2cdcf8u;
    if (mode=="event") gen::unit_0024(c,0,0);
    else if (mode=="transition") gen::unit_006F(c,0,0);
    else if (alternate) { c.r[31].w[0]=0x2d3c94; gen::unit_0073(c,230,0); }
    else gen::unit_0074(c,0,0);
    check(flips==1 && reads==560 && c.pc==(0x1344ac|kUnwind),"real AOT preemption at bank-switch boundary");
    st32(0xade9e0,1);
    c.budget=1'000'000;
    if(native && mode=="drift") {
        const auto word=ld32(0x1344ac);st32(0x1344ac,word^4u);
        bool refused=false;
        try {gen::unit_000D(c,36,0);}catch(const std::runtime_error &) {refused=true;}
        check(refused && reads==560,"changed capture code was accepted or partially published");
        st32(0x1344ac,word);
    }
    gen::unit_000D(c,36,0);
    check(c.pc==capture_return && reads==1120 && finishes==(native?0u:1120u) && !fdr && !busdir,"continued capture and original DMA cleanup");
    check(ld32(0xc3ee20)==4096 && ld32(0xc3ee24)==4096,"original capture side effects");
    check(c.r[29].w[0]==return_sp && !c.r[2].d[0],"capture stack and success return changed");
    for(unsigned i=0;i<saved_registers.size();++i)
        check(c.r[16+i].d[0]==saved_registers[i],"capture callee-saved register changed");
    check(setup_tags==expected_setup,"qualified DMA count");
    if(native)check(!writes && !finishes && !mmio,"native author still issued graphics MMIO");
    for (unsigned i=0;i<ng::rgb_bytes;++i) {
        check(g_ram[old+i]==std::uint8_t(i*13+5),"old consumed previous current bytes");
        const unsigned tile=i/768, p=(i%768)/3;
        check(g_ram[current+i]==value(tile>=560,tile%40*16+p%16,tile/40*16+p/16,i%3),"guest current mismatch");
    }
    std::printf("%u setup; %u reads; %u writes; budget=%lld; RAM=%016llx; MMIO=%016llx\n",
                setup_tags,reads,writes,static_cast<long long>(c.budget),
                static_cast<unsigned long long>(checksum),static_cast<unsigned long long>(mmio));
}
