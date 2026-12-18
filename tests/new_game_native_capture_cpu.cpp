// Runs the authenticated New Game, event and scene-transition callsites, common
// capture, old-copy and SDK StoreImage. Only MMIO/library leaves and the GPU byte
// provider are test boundaries; each source retains its original continuation.
#include "at1_native_capture_binding.hpp"
#include "ps2/generated.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace ng = ps2::at1_native_capture_source;
using namespace ps2;
static constexpr unsigned base=0x200000, sp0=0x1e00000, saved=0x58e058;
static constexpr unsigned current=base+ng::current_offset, old=base+ng::old_offset;
static unsigned reads, setup_tags, writes, flips, qwc, madr, finishes;
static unsigned split=560, requests, refills;
static bool hold, refill, deferred, fdr, busdir;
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
static unsigned bank_for(unsigned tile) {
    return tile>=split && (!refill || tile==split);
}
static std::uint8_t captured_byte(unsigned tile,unsigned offset) {
    const auto pixel=offset/3;
    return value(bank_for(tile),tile%ng::columns*ng::tile+pixel%ng::tile,
                 tile/ng::columns*ng::tile+pixel/ng::tile,offset%3);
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
    check(x==reads%40*16 && y==reads/40*16 && bank==bank_for(reads),"per-tile bank or geometry changed");
    for (unsigned row=0;row<16;++row) for (unsigned col=0;col<16;++col) for (unsigned c=0;c<3;++c) {
        const auto byte=value(bank,x+col,y+row,c);
        *dest++=byte;
        checksum=checksum*33+byte;
    }
    if (++reads==split || (refill && reads==split+1)) running->budget=-1;
}

static std::shared_ptr<const at1::display_resources::CaptureReceipt> native_capture(const at1::display_resources::CaptureSpan &request) {
    capture_continuation(running->r[29].w[0]);
    ++requests;
    check(request.valid() && request.resources==ps2::at1_display_source::owner.current() &&
          request.first_tile==reads,"typed native capture range");
    std::vector<std::uint8_t> destination(request.count*ng::tile_bytes);
    auto *output=destination.data();
    for(unsigned tile=reads;tile<reads+request.count;++tile) {
        check(request.color==request.resources->colors[bank_for(tile)],"capture crossed a bank switch");
        for(unsigned offset=0;offset<ng::tile_bytes;++offset) {
            const auto byte=captured_byte(tile,offset);
            *output++=byte;checksum=checksum*33+byte;
        }
    }
    reads+=request.count;
    struct Pixels final : at1::display_resources::CapturePixels {
        std::vector<std::uint8_t> data;
        std::span<const std::uint8_t> read() const override {return data;}
    };
    auto pixels=std::make_shared<Pixels>();
    pixels->data=std::move(destination);
    return std::make_shared<at1::display_resources::ReadyCapture>(
        at1::display_resources::CapturedTiles{std::move(pixels),{},0,request.count*ng::tile_bytes});
}

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize], g_spr[kScratchpadSize];
bool preempt(Cpu &c) {
    if((reads==split && !flips) || (refill && reads==split+1 && !refills)) {
        const auto next=current+reads*ng::tile_bytes;
        const auto *last=ram_access_range(next-ng::tile_bytes,ng::tile_bytes);
        for(unsigned offset=0;offset<ng::tile_bytes;++offset)
            check(last[offset]==captured_byte(reads-1,offset),"yield preceded the last tile write");
        check(ld8(next)==std::uint8_t((next-current)*13+5),"yield exposed future tile bytes");
        check(c.r[16].w[0]==next && c.r[17].w[0]==reads%ng::columns &&
              c.r[18].w[0]==reads/ng::columns,"yield changed the loop continuation registers");
        if(!flips) {++flips;return true;}
        ++refills;
        st32(ng::display+32,0); // a due event can change banks without unwinding
    }
    c.budget=1'000'000;
    return false;
}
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
    check(argc==3,"ARGS: NATIVE normal|hold|alternate|event|transition|refill|drift");
    const bool native=std::strtoul(argv[1],nullptr,10)!=0;
    const auto expected_setup=native?0u:1120u;
    const std::string_view mode(argv[2]);
    const bool alternate=mode=="alternate";
    hold=mode=="hold";
    refill=mode=="refill";
    if(alternate)split=563; // also take a scheduler boundary inside a tile row
    st32(saved,base);
    std::memcpy(g_ram+0x134420,capture_binding::native_capture_code,sizeof(capture_binding::native_capture_code));
    std::memcpy(g_ram+0x1348d0,capture_binding::bank_copy_code,sizeof(capture_binding::bank_copy_code));
    ps2::source_memory_revision::replace_ram(g_ram);
    if(native) {
        ps2::at1_display_source::owner.initialize(ng::display,
            ps2::scene_source::world_epoch.load(),{640,448,at1::display_resources::ColorFormat::rgb8,
            at1::display_resources::DepthFormat::unsigned16},{640,448,true,false});
        ng::issue.store(native_capture);
    }
    st64(0xade670+96,0x140000ull); // FRAME table, display bank 0 in bit 0..8
    st64(0xade670+464,0x14008cull); // display bank 1 (140 pages)
    st32(0xa63f64,0x0033e594); // authenticated PSMCT24 SDK jump table slot
    gen::entries_008F[(0x0033e594-0x0033c000)>>2]=164;
    for (unsigned i=0;i<ng::rgb_bytes;++i) g_ram[current+i]=std::uint8_t(i*13+5);
    Cpu c{};
    c.r[29].w[0]=sp0;
    c.budget=1'000'000;
    if(native && mode=="copy") {
        struct Stalled final : DeviceRamBytes {
            bool released{};
            bool readable() const override {return released;}
            void copy(std::size_t,std::size_t,std::span<std::uint8_t> out) const override {
                check(released,"bank copy read a temporary EE register before the device ran");
                std::fill(out.begin(),out.end(),0x79);
            }
        };
        // The actual retail return exposes only the final four doublewords.
        // Earlier stores must keep their original bytes in both banks.
        auto pending=std::make_shared<Stalled>();
        publish_device_ram(current,ng::rgb_bytes-32,pending);
        constexpr unsigned budget=1'000'000;
        c.budget=budget;
        c.r[31].d[0]=0x100000;
        gen::unit_000D(c,72,0);
        check(c.pc==0x100000 && c.budget==budget-7-840*(5+16*19+4)-2,"bank copy cycle/return changed");
        for(unsigned i=0;i<4;++i)
            check(c.r[5+i].d[0]==ld64(current+ng::rgb_bytes-32+8*i),"bank copy return registers changed");
        check(c.r[12].d[0]==840 && c.r[15].d[0]==0,"bank copy counter changed");
        fill_ram(current,0xab,ng::rgb_bytes-32);
        pending->released=true;
        const auto *result=ram_access_range(old,ng::rgb_bytes);
        for(unsigned i=0;i<ng::rgb_bytes;++i)
            check(result[i]==(i<ng::rgb_bytes-32 ? 0x79 : std::uint8_t(i*13+5)),"old bank lost source version");
        std::puts("PASS stopped bank copy");return 0;
    }
    if(native) {
        // Cold entry executes the caller, the retained old-copy routine and
        // the capture prologue. Then bank-zero tiles use 35+3 cycles apiece
        // and four additional cycles whenever the retained loop wraps a row.
        const int caller=mode=="event" || mode=="transition" ? 2 : alternate ? 9 : 11;
        constexpr int old_copy=7+840*(5+16*19+4)+2,prologue=13+2+5+13;
        const unsigned budgeted_tiles=alternate ? split-1 : split;
        c.budget=caller+old_copy+prologue+budgeted_tiles*38+(budgeted_tiles/ng::columns)*4-!alternate;
    }
    running=&c;
    const auto capture_return = mode=="event" ? 0x1917d8u : mode=="transition" ? 0x2bef84u : 0x2cdcf8u;
    if (mode=="event") gen::unit_0024(c,0,0);
    else if (mode=="transition") gen::unit_006F(c,0,0);
    else if (alternate) { c.r[31].w[0]=0x2d3c94; gen::unit_0073(c,230,0); }
    else gen::unit_0074(c,0,0);
    check(flips==1 && reads==split && c.pc==(0x1344ac|kUnwind),"real AOT preemption at bank-switch boundary");
    st32(0xade9e0,1);
    c.budget=refill ? 0 : 1'000'000;
    if(native && mode=="drift") {
        const auto word=ld32(0x1344ac);st32(0x1344ac,word^4u);
        bool refused=false;
        try {gen::unit_000D(c,36,0);}catch(const std::runtime_error &) {refused=true;}
        check(refused && reads==split,"changed capture code was accepted or partially published");
        st32(0x1344ac,word);
    }
    gen::unit_000D(c,36,0);
    check(c.pc==capture_return && reads==1120 && finishes==(native?0u:1120u) && !fdr && !busdir,"continued capture and original DMA cleanup");
    check(refills==unsigned(refill),"capture skipped a scheduler refill");
    check(ld32(0xc3ee20)==4096 && ld32(0xc3ee24)==4096,"original capture side effects");
    check(c.r[29].w[0]==return_sp && !c.r[2].d[0],"capture stack and success return changed");
    for(unsigned i=0;i<saved_registers.size();++i)
        check(c.r[16+i].d[0]==saved_registers[i],"capture callee-saved register changed");
    check(setup_tags==expected_setup,"qualified DMA count");
    if(native)check(!writes && !finishes && !mmio,"native author still issued graphics MMIO");
    const auto *previous=ram_access_range(old,ng::rgb_bytes);
    const auto *present=ram_access_range(current,ng::rgb_bytes);
    for (unsigned i=0;i<ng::rgb_bytes;++i) {
        check(previous[i]==std::uint8_t(i*13+5),"old consumed previous current bytes");
        check(present[i]==captured_byte(i/ng::tile_bytes,i%ng::tile_bytes),"guest current mismatch");
    }
    std::printf("%u setup; %u reads; %u writes; %u requests; budget=%lld; RAM=%016llx; MMIO=%016llx\n",
                setup_tags,reads,writes,requests,static_cast<long long>(c.budget),
                static_cast<unsigned long long>(checksum),static_cast<unsigned long long>(mmio));
}
