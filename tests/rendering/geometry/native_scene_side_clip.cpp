#include "ps2/generated.hpp"
#include "at1_widescreen.hpp"
#include "at1_scene_lists.hpp"
#include "at1_geometry.hpp"
#include "ps2/system.hpp"
#include "gs/gif.hpp"
#include "gs/gs.hpp"
#include "gs/gpu/gpu.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <source_location>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on = false;
Options g_options{};
std::uint32_t g_watch_base{}, g_watch_end{};
[[noreturn]] void unexpected() { throw std::runtime_error("unexpected slice boundary"); }
void halt(const std::string &reason) { throw std::runtime_error(reason); }
void watch_hit(unsigned, unsigned, const char*) { unexpected(); }
std::uint8_t slow_ld8(unsigned) { unexpected(); }
std::uint16_t slow_ld16(unsigned) { unexpected(); }
std::uint32_t slow_ld32(unsigned) { unexpected(); }
std::uint64_t slow_ld64(unsigned) { unexpected(); }
void slow_ld128(unsigned, Reg128&) { unexpected(); }
void slow_st8(unsigned, std::uint8_t) { unexpected(); }
void slow_st16(unsigned, std::uint16_t) { unexpected(); }
void slow_st32(unsigned, std::uint32_t) { unexpected(); }
void slow_st64(unsigned, std::uint64_t) { unexpected(); }
void slow_st128(unsigned, const Reg128&) { unexpected(); }
bool allow_yield = false;
bool refill_in_place = false;
unsigned preempt_count = 0;
std::int32_t first_preempt_debt = 0;
bool first_preempt_touched_packet = false;
std::int64_t refill_cycles = 0;
bool preempt(Cpu &c) {
    if (!preempt_count++) {
        first_preempt_debt = c.budget;
        first_preempt_touched_packet = std::any_of(g_spr,g_spr+kScratchpadSize,
                                                  [](auto b){return b!=0x5a;});
    }
    if (refill_in_place) { refill_cycles += 9007 - std::int64_t(c.budget); c.budget=9007; return false; }
    if (allow_yield) return true;
    unexpected();
}
std::uint64_t now() { return 0; }
std::uint64_t frame_count() { return 0; }
std::uint64_t scheduled_at(int) { unexpected(); }
void schedule(int,std::uint64_t,std::function<void()>) { unexpected(); }
}
namespace ps2::hw { void intc_raise(unsigned) { unexpected(); } }
namespace ps2::vu { unsigned g_trace_vu1_pc; void trace_dump(const char *) { unexpected(); } }
namespace ps2::gs::queue {
bool active() { return false; }
}

namespace {
using namespace ps2;
constexpr unsigned camera=0x1900000, display=0xade9c0, list=0x1920000, poly=list+16,
                   sp=0x1e00000, gp=0xa7ea70, floor_slot=0x4b6, textures=0xadeae0;
constexpr std::uint64_t tex0=0x7755;
using Triangle = std::array<gs::Vertex,3>;
std::vector<Triangle> triangles;
std::vector<at1_geometry::Draw> field_draws;
bool observe_floor(const gs::State &s,const at1_geometry::Draw &d) {
    if(d.header.tex0!=s.ctx[(d.header.prim>>9)&1].tex0) throw std::runtime_error("wrong ordered floor texture");
    field_draws.push_back(d);return false;
}
void check(bool result, const char *msg) { if (!result) throw std::runtime_error(msg); }
unsigned bits(float v) { return std::bit_cast<unsigned>(v); }
Reg128 vec(float x,float y,float z,float w) { Reg128 r{}; r.w[0]=bits(x);r.w[1]=bits(y);r.w[2]=bits(z);r.w[3]=bits(w);return r; }
Cpu cpu() { Cpu c{}; c.r[28].w[0]=gp; c.r[29].w[0]=sp; c.r[31].w[0]=0x100000;
            c.budget=100000; c.vu0.vf[0]=vec(0,0,0,1); return c; }
}

namespace ps2::gs::gpu {
Mode g_current_mode=Mode::primary;
void draw(const State &s, const Vertex *vertices, int count) {
    check((s.prim&7u)==5 && count==3 && s.ctx[(s.prim>>9)&1u].tex0==tex0,
          "native GS material and original triangle fan");
    triangles.push_back({vertices[0],vertices[1],vertices[2]});
}
bool draw_native_qmap_kick(const State &, const Vertex *, int, const atlas_dma::Kick *,
                           const atlas_dma::quad_kick::Endpoint &) { unexpected(); }
bool draw_title_sprite(const State &, const Vertex *, int) { unexpected(); }
void consume_title_sprite(const State &, const Vertex *) { unexpected(); }
bool draw_authored_rgb24_band(const State &, const Vertex *, std::span<const std::uint8_t>) { unexpected(); }
bool pull_native_capture_page(std::uint8_t *, unsigned, unsigned) { unexpected(); }
void load_clut(std::uint64_t,std::uint64_t) {}
void image_begin(const State &) { unexpected(); }
void image_data(const std::uint8_t *,std::size_t) { unexpected(); }
void local_copy(const State &) { unexpected(); }
void texflush() { unexpected(); }
void flush() { unexpected(); }
void wait_idle() { unexpected(); }
void download(std::uint8_t *,unsigned,unsigned) { unexpected(); }
bool download_async(std::uint8_t *,unsigned,unsigned,unsigned) { unexpected(); }
}

namespace gen {
using namespace ps2;
void unit_0015(Cpu&,unsigned,unsigned);
void original_unit_0015(Cpu&,unsigned,unsigned);
void original_unit_0016(Cpu&,unsigned,unsigned);
void unit_0016(Cpu&,unsigned,unsigned);
void unit_0090(Cpu&,unsigned,unsigned);
void unit_0001(Cpu&,unsigned,unsigned);
void unit_0003(Cpu&,unsigned,unsigned);
unsigned flushed_index{}, flushed_qwc{}, flush_step{}, material_calls{};
void resolve_material(Cpu &c, unsigned entry) {
    check(c.r[4].d[0] == display && c.r[5].w[0] < 0x8000u,
          "original material helper receives owner and slot, not geometry");
    const auto t = textures+320*c.r[5].w[0];
    ++material_calls;
    if (entry == 92u) {
        check(c.r[31].d[0] == 0x157b70u && (ld32(t) & 0x80000000u), "original pending texture resolver");
        st32(t,32);
    } else {
        check(entry == 108u && c.r[31].d[0] == 0x157bbcu && ld16(t+304) != ld16(t+306),
              "original pending palette resolver");
        st16(t+304,ld16(t+306));
    }
    // Actual retail caller/continuation is retained. Control only the external
    // allocator/upload: no geometry input, one observable descriptor update.
    c.pc = c.r[31].w[0];
}
bool allow_rollover{};
// Execute the exact original 10694C/1069D0 bank switch; its peripheral
// synchronization and DMA start are the only observed external boundaries.
void unit_008F(Cpu &c, unsigned entry, unsigned) {
    check(allow_rollover, "unexpected original packet rollover");
    if (entry==253u) check(flush_step++==0 && c.r[31].d[0]==0x106980u, "original DMA sync");
    else if (entry==132u) check(flush_step++==1 && c.r[31].d[0]==0x10698cu, "original GS sync");
    else {
        check(entry==239u && flush_step++==3 && c.r[31].d[0]==0x1069ccu, "one original DMA submit");
        flushed_index=ld32(display+64); flushed_qwc=c.r[6].w[0];
        check(c.r[5].w[0]==0x80000000u+8192u*flushed_index &&
              flushed_qwc==(ld32(display)-ld32(display+4))/16u, "original DMA address and QWC");
    }
    c.pc=c.r[31].w[0];
}
void unit_008B(Cpu &c,unsigned entry,unsigned) {
    check(allow_rollover && entry==123u && flush_step++==2 && c.r[31].d[0]==0x106994u,
          "original finish sync before DMA submit");
    c.pc=c.r[31].w[0];
}
void finish_list_setup(Cpu &c, unsigned entry) {
    check((entry==67 && c.r[31].w[0]==0x15b7ac) || (entry==115 && c.r[31].w[0]==0x15b7bc) ||
          (entry==151 && c.r[31].w[0]==0x15b7e4), "retained list prep/teardown call order");
    // Asset loading, authored list preparation and restore are external;
    // retain the actual wrapper that sets every clip argument/return address.
    c.pc=c.r[31].w[0];
}
#include "scene_side_clip.inc"
}

namespace {
struct Result {
    std::array<std::uint8_t,kScratchpadSize> scratch;
    unsigned qwc, size, count;
    std::vector<Triangle> draws;
    Cpu end;
    unsigned resume_pc{};
    unsigned flush_steps{}, flushed_qwc{}, final_bank{}, material_calls{};
    unsigned preempts{};
    std::int32_t preempt_debt{};
    bool preempt_touched_packet{};
    std::int64_t charged_cycles{};
};
using Quad = std::array<Reg128,4>;
Quad quad(float left,float right,float y=0,float z=1024) {
    return {vec(left,y-40,z,1),vec(right,y-40,z,1),vec(right,y+40,z,1),vec(left,y+40,z,1)};
}
Result draw(std::span<const Reg128> pos, bool use_original=false, unsigned bank_index=0, unsigned cursor_qwc=0,
            unsigned written_qwc=0, unsigned kind=1, unsigned slot=floor_slot, bool yield=false,
            bool wrong_owner=false, float projection_scale=1.f, bool refill=false, bool drift=false,
            bool in_place=false, bool rotate=false, int entry_budget=0, unsigned unresolved=0,
            bool explicit_entry_budget=false, const float *author_pan=nullptr) {
    auto c=cpu();
    register_units(use_original ? gen::original_units : gen::native_units, std::size(gen::native_units));
    allow_yield=yield || refill;
    refill_in_place=in_place;
    if (yield) c.budget=190;
    if (refill) c.budget=627; // 486 at the authenticated clip seam after retail setup
    if (entry_budget || explicit_entry_budget) c.budget=entry_budget+141; // actual charged retail setup before 157A30
    const auto given=c.budget;
    preempt_count=0;first_preempt_debt=0;first_preempt_touched_packet=false;refill_cycles=0;
    gen::allow_rollover=rotate;
    gen::flush_step=gen::flushed_index=gen::flushed_qwc=gen::material_calls=0;
    const unsigned bank=kScratchpadBase+8192*bank_index, start=bank+16*cursor_qwc;
    std::memset(g_spr,0x5a,kScratchpadSize);
    std::memset(g_ram+sp-1600,0x5a,1600);
    st32(camera,display);st32(display,start);st32(display+4,bank);st32(display+48,written_qwc);
    st32(display+64,bank_index);st32(display+100,0);
    st32(gp-17172,1);
    if(!author_pan) {
        st32(list,0x1940000);st32(list+368,0);
        st8(poly+336,std::uint8_t(pos.size()));st8(poly+338,0);st16(poly+340,slot);
        for (unsigned i=0;i<pos.size();++i) {
            st128(poly+176+i*16,pos[i]);
            const float x=std::bit_cast<float>(pos[i].w[0]), y=std::bit_cast<float>(pos[i].w[1]);
            st128(poly+16+i*16,vec((x+700)/1400.f,(y+40)/80.f,1,0));
        }
    }
    const unsigned texture=textures+320*slot;
    st32(texture,unresolved==1 ? 0x80000000u : 32u);
    st32(texture+4,16);st16(texture+16,kind);st16(texture+26,64);st64(texture+32,tex0);
    st16(texture+304,0);st16(texture+306,unresolved==2 ? 1 : 0);
    c.r[4].w[0]=camera;c.r[5].w[0]=list;
    c.vu0.vf[16]=vec(author_pan?.0625f:1.f,0,0,0);c.vu0.vf[17]=vec(0,author_pan?.125f:1.f,0,0);
    c.vu0.vf[18]=vec(0,0,1,0);c.vu0.vf[19]=author_pan?vec(*author_pan,-128,1024,1):vec(0,0,0,1);
    // Preserve XY and projected Z while choosing the precision of the source
    // writer's integer W (157AB8/157C88), which is independent of those lanes.
    const float k=projection_scale;
    c.vu0.vf[20]=vec(k,0,0,0);c.vu0.vf[21]=vec(0,k,0,0);
    c.vu0.vf[22]=vec(2*k,2*k,0,k/1024);c.vu0.vf[23]=vec(0,0,512*k,0);
    if (wrong_owner) {
        c.r[5].w[0]=poly;c.r[6].w[0]=camera+1024;c.r[7].w[0]=camera+1088;c.r[8].w[0]=4;
        c.pc=0x157960;
    } else c.pc=0x15b730;
    dispatch(c,0,0);
    unsigned resume_pc=0;
    if (refill && !in_place) {
        check((c.pc & kUnwind) && c.r[29].w[0]!=sp, "retail continuation suspended");
        c.pc &= ~kUnwind;
        resume_pc=c.pc;
        refill_cycles += 9007 - std::int64_t(c.budget);
        c.budget=9007; // mock the scheduler at the actual yield, account for all budget debt
        allow_yield=false;
        if (drift) st32(poly+176, bits(-701.f));
        for (unsigned i=0; c.pc!=0x100000 && i<5; ++i) {
            check(has_code(c.pc), "resume PC must be registered by the retail AOT table");
            dispatch(c,0,0);
        }
        check(c.pc==0x100000 && c.r[29].w[0]==sp, "actual continuation chain completed");
    } else if (yield) check((c.pc & kUnwind) && c.r[29].w[0]!=sp,"clip can suspend before projection");
    else check(c.pc==0x100000 && c.r[29].w[0]==sp,"original list emitter did not return");
    const unsigned final_bank=ld32(display+4), end=ld32(display);
    const unsigned packet_start=rotate ? final_bank : start, size=end-packet_start;
    check(end>=packet_start && end<=final_bank+8192 && size%16==0,"original cursor stays inside actual bank");
    check((rotate && gen::flush_step==4 && gen::flushed_index==bank_index &&
           final_bank==kScratchpadBase+8192u*(bank_index^1u)) ||
          (!rotate && !gen::flush_step && final_bank==bank), "exactly the original bank rotation");
    const auto *packet=g_spr+(packet_start-kScratchpadBase);
    const unsigned material_prefix=size && kind>=2?2:0;
    const unsigned prefix=rotate ? 0 : material_prefix;
    const unsigned count=size ? (ld32(packet_start+16*prefix+32)&0x7fffu) : 0;
    if (size) check(count>=3 && size==16*prefix+48+48*count && ld64(packet_start+16*prefix+16)==tex0,
                    "original GIF envelope, prefix and packed loop count");
    check(ld32(display+48)==(rotate ? 0 : written_qwc)+(size/16)+(prefix ? 1 : 0),
          "exact accounting versus packet cursor advance");
    for (unsigned i=0;i<kScratchpadSize;++i) {
        const unsigned addr=i+kScratchpadBase;
        if (!(addr>=packet_start && addr<end) && !(rotate && addr>=start && addr<start+16*material_prefix))
            check(g_spr[i]==0x5a,"packet touched other bank/prefix/suffix");
    }
    triangles.clear();
    gif::render_reset();
    gs::g_state={};gs::g_state.prmodecont=1;
    if (size) gif::render(3,packet,size/16);
    check(triangles.size()==(size?count-2:0),"actual GIF/GS consumes exactly the reserved triangle fan");
    Result result{};
    std::memcpy(result.scratch.data(),g_spr,result.scratch.size());
    result.qwc=ld32(display+48);result.size=size;result.count=count;result.draws=triangles;result.end=c;result.resume_pc=resume_pc;
    result.flush_steps=gen::flush_step; result.flushed_qwc=gen::flushed_qwc; result.final_bank=final_bank;
    result.material_calls=gen::material_calls;
    result.preempts=preempt_count;result.preempt_debt=first_preempt_debt;
    result.preempt_touched_packet=first_preempt_touched_packet;
    result.charged_cycles=given+refill_cycles-c.budget;
    return result;
}
std::pair<int,int> extents(const Result &r) {
    int lo=65535, hi=0;
    for(const auto &t:r.draws) for(const auto &v:t) {
        lo=std::min(lo,int(v.x));hi=std::max(hi,int(v.x));
    }
    return {lo-1728*16,hi-1728*16};
}
void same(const Result &stock, const Result &current,
          std::source_location at = std::source_location::current()) {
    if (!(stock.scratch==current.scratch && stock.qwc==current.qwc &&
          stock.size==current.size && stock.flush_steps==current.flush_steps &&
          stock.flushed_qwc==current.flushed_qwc && stock.final_bank==current.final_bank &&
          stock.material_calls==current.material_calls))
        throw std::runtime_error("stock packet or side effects changed at line " + std::to_string(at.line()));
}

}

int main(int argc,char **argv) {
    check(argc==2,"ELF argument");
    std::ifstream elf(argv[1],std::ios::binary);
    const std::vector<std::uint8_t> boot{std::istreambuf_iterator<char>(elf),std::istreambuf_iterator<char>()};
    check(boot.size()==9974324,"read authenticated ELF");
    std::memcpy(g_ram+0x100000,boot.data()+0x1000,9938616);
    const auto stage_material=ld32(0x887bf0+61*352+12);
    check(stage_material==0x4d7ef0 && ld32(stage_material)==0x4af320 &&
          ld16(ld32(stage_material))==floor_slot && ld32(0x4a93e4)==floor_slot &&
          !std::strcmp(reinterpret_cast<const char*>(g_ram+ld32(0x4a93ec)),"res/BG/BM47/BM47_01.tim"),
          "first-battle stage -> original floor slot");
    const auto crossing=quad(-700,700);
    auto c=cpu();c.r[4].w[0]=camera;
    for (unsigned i=0;i<4;++i) { Reg128 row{}; row.w[i]=bits(1);st128(camera+80+16*i,row); }
    gen::unit_0015(c,76u,0);
    check(c.pc==0x100000 && ld32(camera+1152)==4,"original four-plane builder");
    std::array<std::uint8_t,132> planes{};
    std::memcpy(planes.data(),g_ram+camera+1024,planes.size());
    const auto classic=draw(crossing,true);
    const std::array fringes{quad(-410,-350),quad(350,410)};
    for (const auto &p : fringes) {
        const auto stock=draw(p,true), native=draw(p);
        check(!stock.size && !native.size, "4:3 rejects the fringe before a wide frame begins");
    }
    same(classic,draw(crossing)); // 4:3/no cold bind
    same(draw(crossing,true,0,500,502,1,floor_slot,false,false,1.f,false,false,false,true),
         draw(crossing,false,0,500,502,1,floor_slot,false,false,1.f,false,false,false,true));
    same(draw(crossing,true,0,0,0,1,floor_slot,false,false,1.f,true),
         draw(crossing,false,0,0,0,1,floor_slot,false,false,1.f,true));
    auto &player=ps2::at1_widescreen::session();
    std::string error;
    check(player.bind_cold_boot(boot,error),"real cold bind");
    same(classic,draw(crossing)); // bound but no game-owned frame
    check(player.begin_frame(1),"active widescreen frame");
    const auto wide=draw(crossing);
    const auto [cl,cr]=extents(classic);const auto [wl,wr]=extents(wide);
    check(cl>=-1 && cl<=1 && cr>=10239 && cr<=10241,"retail producer clips at source x=0/640");
    // Nominal 16:9 covers source x=-106.67..746.67; the extra 64 logical
    // pixels extend it to -192..832. Projector quantizes to 1/16.
    check(std::abs(wl+3072)<=2 && std::abs(wr-13312)<=2,
          "PLAYER preserves 64 logical pixels of geometry past each visible edge");
    const auto fringe=quad(-590,-550);
    const auto fringe_triangle=std::span(fringe).first<3>();
    check(!draw(fringe_triangle).size,"floor triangle outside the 16:9 apron");
    ::at1::camera::publish_x_scale(.625f);
    const auto [al,ar]=extents(draw(crossing));
    check(std::abs(al+4710)<=2 && std::abs(ar-14950)<=2,
          "the authenticated clip writer uses the active 32:15 chart on both planes");
    const auto expanded_triangle=draw(fringe_triangle);
    check(expanded_triangle.count==3 && expanded_triangle.draws.size()==1,
          "authenticated three-vertex floor reaches the unchanged GIF writer on the wider chart");
    ::at1::camera::publish_x_scale(1.f);
    same(classic,draw(crossing)); // same bound source, identity chart
    ::at1::camera::publish_x_scale(.75f);
    for (const auto &p : fringes) {
        const auto roomy=draw(p);
        const auto resumed=draw(p,false,0,0,0,1,floor_slot,false,false,1.f,true,false,false,false,190);
        check(roomy.count==4 && resumed.resume_pc==0x1588bc && resumed.preempt_debt==-46 &&
              !resumed.preempt_touched_packet && resumed.charged_cycles==roomy.charged_cycles,
              "190-cycle fringe resumes at the native edge with exact retail debt");
        same(roomy,resumed);
        std::cout << "4:3-culled fringe: native resume 0x1588bc at 190 cycles, packet " << roomy.qwc << " QWC\n";
    }
    for (const auto &r : {&classic,&wide}) for(const auto &t:r->draws) for(const auto &v:t) {
        const float authored_u=(float(int(v.x)-1728*16)/16.f-320.f+700.f)/1400.f;
        check(std::abs(v.s/v.q-authored_u)<.001f && v.z==512 && v.y>= (1824+184)*16 && v.y<= (1824+264)*16,
              "actual GS perspective UV slope, Y and Z unchanged");
    }
    for (const auto &fringe : {quad(-505,-490),quad(490,505)}) {
        check(!draw(fringe,true).size && draw(fringe).size,
              "geometry just outside 16:9 reaches the packet consumer");
    }
    for (const auto &outside : {quad(-545,-520),quad(520,545)}) {
        same(draw(outside,true),draw(outside));
    }

    const auto lower = quad(-150,150,270);
    const auto corner = quad(340,490,270);
    for (const auto &edge : {lower,corner}) {
        const auto stock = draw(edge,true), padded = draw(edge);
        check(!stock.size && padded.count==4,"bottom apron reaches an original floor fan");
        unsigned ymax = 0;
        for (const auto &triangle : padded.draws) for (const auto &v : triangle) {
            ymax = std::max(ymax,unsigned(v.y));
            check(v.y>=(1824+454)*16 && v.z==512 &&
                  std::abs(v.t/v.q-(float(v.y)/16.f-1824.f-184.f)/80.f)<.001f,
                  "bottom clip retains untouched XY projection, depth and authored perspective");
        }
        check(std::abs(int(ymax)-(1824+448)*16-1274)<=1,"floor ends at the projected bottom apron");
    }
    for (const auto &p : {quad(-150,150,350),quad(520,545,270),quad(340,490,350)})
        same(draw(p,true),draw(p));
    const auto upper = quad(-150,150,-280);
    same(draw(upper,true),draw(upper)); // original floor clipper has no top half-space

    // The camera can cross the input quad (e.g. a close battle shot). The
    // retail near plane cuts off the two behind-camera corners before Q=1/W.
    const Quad near_crossing{vec(-700,-40,1024,1),vec(700,-40,1024,1),
                             vec(700,20,-1024,1),vec(-700,20,-1024,1)};
    const auto near_draw=[&](bool stock){return draw(near_crossing,stock,0,0,0,1,floor_slot,false,false,64.f);};
    const auto near_classic=near_draw(true), near_wide=near_draw(false);
    const auto [ncl,ncr]=extents(near_classic);
    const auto [nl,nr]=extents(near_wide);
    std::cout << "near crossing: stock ["<<ncl<<','<<ncr<<"], PLAYER ["<<nl<<','<<nr<<"]"<<std::endl;
    check(std::abs(ncl-cl)<=1 && std::abs(ncr-cr)<=1,"stock projects the near-clipped quad with a 4:3 aperture");
    check(std::abs(nl-wl)<=1 && std::abs(nr-wr)<=1,"near-crossing retained quad reaches both 16:9 sides");
    bool near_edge=false;
    for (const auto &triangle:near_wide.draws) for (const auto &v:triangle) {
        const float w=512.f/float(v.z);
        const float x=(float(int(v.x)-1728*16)/16.f-320.f)*w;
        const float q=w<.201f ? 1.f/12.f : 1.f/64.f;
        check(w>=.199f && w<=1.001f && std::abs(v.q-q)<.00001f &&
              std::abs(v.s/v.q-(x+700.f)/1400.f)<.001f &&
              std::abs(v.t/v.q-(1.f-w)*.375f)<.001f, "near plane and authored perspective STQ are retained");
        near_edge |= w<.201f;
    }
    check(near_edge,"near crossing really results in retail near-plane vertices");
    check(draw(crossing,false,1,0,0,1,floor_slot+1).size==wide.size,"same path on second bank and foreign texture ID");
    for (const auto &p : {quad(-150,150),quad(-700,700,350),quad(-700,700,0,1),quad(-700,700,0,-1024)})
        same(draw(p,true),draw(p));
    const auto suspended_crossing=draw(crossing,false,0,0,0,1,floor_slot,true);
    check((suspended_crossing.end.pc & ~kUnwind)==0x1588bc && !suspended_crossing.size &&
          suspended_crossing.preempts==1 && suspended_crossing.preempt_debt<0 &&
          !suspended_crossing.preempt_touched_packet,
          "crossing fan suspends at the original plane edge continuation");
    same(draw(crossing,true,0,0,0,1,floor_slot,false,true),draw(crossing,false,0,0,0,1,floor_slot,false,true));

    Quad grows{vec(-400,-40,1024,1),vec(100,-40,1024,1),vec(100,40,1024,1),vec(-560,40,1024,1)};
    const auto original_grows=draw(grows,true);
    check(original_grows.count==4 && draw(grows).count==5,"growth of original fan under side clipping");
    const auto low=[&](bool stock,bool drift=false) { return draw(grows,stock,0,0,0,1,floor_slot,false,false,1.f,true,drift); };
    const auto low_stock=low(true), low_wide=low(false);
    const auto normal_wide=draw(grows);
    check(low_stock.count==4 && low_wide.count==5 &&
          low_wide.resume_pc==0x1588bc && low_wide.preempts==1 &&
          !low_wide.preempt_touched_packet,
          "low-budget crossing fan suspends inside the native plane, before packet writes");
    check(low_wide.scratch==normal_wide.scratch && low_wide.qwc==normal_wide.qwc &&
          low_wide.charged_cycles==normal_wide.charged_cycles,
          "resumed fan matches the normal widened producer and its actual EE charge");
    const auto drifted=low(false,true);
    check(drifted.scratch==normal_wide.scratch && drifted.qwc==normal_wide.qwc &&
          drifted.charged_cycles==normal_wide.charged_cycles,
          "already accepted clip operands survive source-list edits during projection suspension");
    const auto refill=[&](bool stock) { return draw(grows,stock,0,0,0,1,floor_slot,false,false,1.f,true,false,true); };
    const auto refill_stock=refill(true), refill_wide=refill(false);
    check(refill_stock.count==4 && refill_wide.scratch==normal_wide.scratch &&
          refill_wide.charged_cycles==normal_wide.charged_cycles,
          "an in-place refill preserves the same wide clip, packet and cycle charge");
    // Two independent quad/material inputs, each with an admitting stock
    // fan. Cross the real writer bank limit; do not synthesize a rollover.
    const auto viola_list=ld32(0x887bf0+13*352+12);
    const auto grass=ld16(ld32(viola_list+96));
    check(viola_list==0x4ba250 && grass==0x396, "retail Viola foreground floor selector");
    const auto bank_limited=[&](const Quad &p,bool stock,unsigned bank,unsigned slot,unsigned kind,int budget=0) {
        return draw(p,stock,bank,500,502,kind,slot,false,false,1.f,false,false,budget!=0,true,budget);
    };
    for (unsigned arm=0; arm<2; ++arm) {
        const auto p=arm ? quad(-610,540,-15,900) : crossing;
        const auto slot=arm ? floor_slot : grass, kind=1+arm;
        const auto stock=bank_limited(p,true,arm,slot,kind,arm ? 190 : 0);
        const auto repaired=bank_limited(p,false,arm,slot,kind,arm ? 190 : 0);
        const auto roomy=draw(p,false,0,0,0,kind,slot);
        check(stock.count==4 && repaired.count==4 && roomy.count==4 &&
              extents(stock)!=extents(repaired) && extents(repaired)==extents(roomy),
              "same-size fan keeps both wide fringes after original rollover");
        const auto same_bank_roomy_budget=bank_limited(p,false,arm,slot,kind);
        const auto old=8192*arm, next=8192*(arm^1u), prefix=16*2*arm;
        check(repaired.flushed_qwc==500+2*arm && repaired.flushed_qwc==stock.flushed_qwc &&
              repaired.flush_steps==stock.flush_steps && repaired.final_bank==stock.final_bank &&
              repaired.qwc==stock.qwc && repaired.charged_cycles==same_bank_roomy_budget.charged_cycles &&
              !std::memcmp(stock.scratch.data()+old,repaired.scratch.data()+old,8192) &&
              !std::memcmp(repaired.scratch.data()+next,roomy.scratch.data()+prefix,repaired.size),
              "original bank transfer, accounting, EE time, and wide packet bytes");
    }
    // Fully classic-culled fans (no stock projection continuation) used
    // to vanish only when material work or bank reservation was pending.
    // Exercise both source materials, both sides and both scratch banks.
    for(const auto &p:{quad(-410,-350),quad(350,410)})
    for(unsigned slot:{floor_slot,unsigned(grass)})
    for(unsigned kind:{1u,2u}) {
        const auto classic_empty=draw(p,true,0,0,0,kind,slot);
        const auto roomy=draw(p,false,0,0,0,kind,slot);
        check(!classic_empty.size && roomy.count==4,"fully clipped fringe witness");
        // Classic never projects this fan. Wide applies its own aperture before
        // the first edge. Both scheduler outcomes must retain those live operands.
        for(int budget:{-1,0,1,190}) {
            const auto suspended=draw(p,false,0,0,0,kind,slot,false,false,1.f,true,false,false,false,budget,0,true);
            const auto refilled=draw(p,false,0,0,0,kind,slot,false,false,1.f,true,false,true,false,budget,0,true);
            check(suspended.resume_pc==0x1588bc && suspended.preempts==1 &&
                  suspended.preempt_debt==budget-(budget==190 ? 236 : 125) &&
                  !suspended.preempt_touched_packet && refilled.preempts==1 && refilled.preempt_debt==suspended.preempt_debt &&
                  !refilled.preempt_touched_packet,
                  "fully clipped native fan services real budget debt before writing any packet");
            check(suspended.count==roomy.count && refilled.count==roomy.count &&
                  suspended.qwc==roomy.qwc && refilled.qwc==roomy.qwc &&
                  suspended.scratch==roomy.scratch && refilled.scratch==roomy.scratch &&
                  suspended.charged_cycles==roomy.charged_cycles && refilled.charged_cycles==roomy.charged_cycles,
                  "yield/resume and in-place refill preserve wide fan and exact original EE charge");
        }
        for(unsigned bank:{0u,1u}) for(unsigned unresolved:{1u,2u}) {
            const auto stock=draw(p,true,bank,19,19,kind,slot,false,false,1.f,false,false,false,false,0,unresolved);
            const auto recovered=draw(p,false,bank,19,19,kind,slot,false,false,1.f,false,false,false,false,0,unresolved);
            const auto reference=draw(p,false,bank,19,19,kind,slot);
            check(!stock.size && !stock.material_calls && recovered.material_calls==1 &&
                  recovered.count==roomy.count && recovered.scratch==reference.scratch &&
                  extents(recovered)==extents(roomy),"fully clipped fan survives pending material");
        }
        for(unsigned bank:{0u,1u}) {
            const auto rotated=draw(p,false,bank,500,502,kind,slot,false,false,1.f,false,false,false,true);
            const auto next=8192u*(bank^1u),prefix=kind>=2?32u:0u;
            check(rotated.count==roomy.count && extents(rotated)==extents(roomy) &&
                  rotated.final_bank==kScratchpadBase+next && rotated.flush_steps==4 &&
                  !std::memcmp(rotated.scratch.data()+next,roomy.scratch.data()+prefix,rotated.size),
                  "fully clipped fan survives original bank rotation");
        }
    }
    // A source-list write during the 190-cycle unwind cannot retroactively
    // replace the world-space vertices already owned by the native frame.
    for (const auto &p : {quad(350,410), quad(-410,-350)}) {
        const auto after_yield=[&](bool stock, bool drift=false) {
            return draw(p,stock,0,0,0,1,grass,false,false,1.f,true,drift,false,false,190);
        };
        const auto stock=after_yield(true), resumed=after_yield(false);
        const auto roomy=draw(p,false,0,0,0,1,grass);
        check(!stock.size && stock.resume_pc && roomy.count==4,
              "retail wholly clipped control really yields, with a visible wide reference");
        check(resumed.resume_pc==0x1588bc && resumed.preempt_debt==-46 && !resumed.preempt_touched_packet,
              "190-cycle wide-only fan reaches the live plane edge with exact retail debt");
        same(roomy,resumed);
        same(roomy,after_yield(false,true));
        std::cout << "wholly clipped fringe: native resume 0x" << std::hex << resumed.resume_pc << std::dec
                  << ", stock/current QWC " << stock.qwc << '/' << resumed.qwc << '\n';
    }
    const auto pending=[&](const Quad &p,bool stock,unsigned unresolved) {
        return draw(p,stock,0,19,19,1,grass,false,false,1.f,false,false,false,false,0,unresolved);
    };
    const auto resolved=pending(crossing,false,0);
    for (unsigned unresolved : {1u,2u}) {
        const auto stock=pending(crossing,true,unresolved), wide=pending(crossing,false,unresolved);
        check(stock.material_calls==1 && wide.material_calls==1 && stock.count==4 && wide.count==4 &&
              wide.qwc==stock.qwc &&
              extents(stock)!=extents(wide) && wide.scratch==resolved.scratch,
              "unresolved material preserves original call and equal-count footprint, while widening the fan");
        const auto grow_stock=pending(grows,true,unresolved), grow_wide=pending(grows,false,unresolved);
        const auto grow_resolved=pending(grows,false,0);
        check(grow_stock.count==4 && grow_wide.count==5 && grow_wide.material_calls==1 &&
              grow_wide.scratch==grow_resolved.scratch,
              "pending texture or palette retains a growing wide fan through the original material call");
    }
    const auto reserved=100000-classic.end.budget-141+1;
    for (const auto budget : {-1, 190, reserved}) {
        const auto bounded=[&](bool stock) {
            return draw(crossing,stock,0,0,0,1,grass,false,false,1.f,false,false,true,false,budget);
        };
        const auto stock=bounded(true), repaired=bounded(false);
        check(stock.count==4 && repaired.scratch==wide.scratch && stock.qwc==repaired.qwc &&
              repaired.charged_cycles==wide.charged_cycles && !repaired.flush_steps,
              "entry or downstream budget limit cannot change the accepted clip or its actual charge");
    }
    // Both source battle lists must keep their two fringes when the bank,
    // scheduler or live material changes between consecutive invocations.
    // This trapezoid clips to six classic vertices but four wide vertices;
    // refusing the changed count removed both sides while retaining center.
    const Quad shrinks{vec(-400,-40,1024,1),vec(400,-40,1024,1),
                       vec(200,40,1024,1),vec(-200,40,1024,1)};
    const auto shrink_stock=draw(shrinks,true), shrink_wide=draw(shrinks);
    check(shrink_stock.count==6 && shrink_wide.count==4 &&
          extents(shrink_wide).first<0 && extents(shrink_wide).second>640*16,
          "two-sided layer fixture preserves center while changing the clipped fan count");
    for (unsigned cycle=0; cycle<2; ++cycle) for (const auto slot : {floor_slot,unsigned(grass)})
    for (unsigned bank=0; bank<2; ++bank) for (unsigned kind : {1u,2u})
    for (const auto &p : {grows,shrinks}) {
        const auto roomy=draw(p,false,0,0,0,kind,slot);
        const auto rotated=bank_limited(p,false,bank,slot,kind,cycle ? 190 : 0);
        const auto next=8192u*(bank^1u), prefix=kind>=2 ? 32u : 0u;
        check(rotated.count==roomy.count && extents(rotated)==extents(roomy) &&
              rotated.final_bank==kScratchpadBase+next && rotated.flush_steps==4 &&
              !std::memcmp(rotated.scratch.data()+next,roomy.scratch.data()+prefix,rotated.size),
              "both battle lists retain changed-count side layers across both original scratch banks");
        for (unsigned unresolved : {1u,2u}) {
            const auto expected=draw(p,false,0,19,19,kind,slot);
            const auto actual=draw(p,false,0,19,19,kind,slot,false,false,1.f,false,false,
                                   cycle!=0,false,cycle ? 190 : 0,unresolved);
            check(actual.count==expected.count && actual.material_calls==1 &&
                  actual.scratch==expected.scratch && extents(actual)==extents(expected),
                  "both battle lists retain changed-count side layers across material work and budget refill");
        }
    }
    // 10E194 charges 3 but stores 2; the original 5-vertex fan adds 18
    // QW to both. The accounting must cover the physical cursor, and the
    // original four-vertex fallback still fits in each negative control.
    auto edge=draw(grows,false,0,490,490,2);
    check(edge.count==5 && edge.size==20*16 && edge.qwc==511,"exact reservation includes material prefix");
    same(draw(grows,true,0,493,490,2),draw(grows,false,0,493,490,2));
    const auto charged_grow=draw(grows,false,1,490,491,2,floor_slot,false,false,1.f,false,false,false,true);
    check(charged_grow.count==5 && charged_grow.qwc==18 && charged_grow.flushed_qwc==492 &&
          charged_grow.final_bank==kScratchpadBase && charged_grow.flush_steps==4,
          "expanded fan uses the original rollover when its actual charge reaches the bank boundary");
    // An allocated direct-color floor needs no CLUT. The original writer
    // already accepts kind=0, so that material must not select classic X.
    for(float native_scale:{.75f,6.f/7.f}) { // 16:9 and 14:9
        ::at1::camera::publish_x_scale(native_scale);
        for(const auto &p:{quad(-379,-350),quad(350,379)}) {
            const auto classic=draw(p,true,0,0,0,0);
            const auto direct=draw(p,false,0,0,0,0);
            const auto resident=draw(p,false,0,0,0,1);
            check(!classic.size && !direct.material_calls && direct.count==4 &&
                  direct.draws.size()==2 && direct.scratch==resident.scratch,
                  "palette-free side floor uses the same native aperture and original fan writer");
        }
    }
    ::at1::camera::publish_x_scale(1.f);
    same(draw(grows,true,0,0,0,0),draw(grows,false,0,0,0,0));
    ::at1::camera::publish_x_scale(.75f);
    // Twisted/nonconvex inputs can exceed the convex growth bound. The first
    // fills ten slots on the wide path; an eleventh must stop before emission.
    const Quad ten{vec(-305,196,219,1),vec(313,18,372,1),vec(-490,147,122,1),vec(149,-60,252,1)};
    const Quad eleven{vec(-343,160,125,1),vec(258,-119,328,1),vec(-409,142,245,1),vec(169,16,276,1)};
    check(draw(ten,true).count==8 && draw(ten).count==10,"all ten fixed work/packet entries are usable");
    const auto cap=draw(eleven,true);
    check(cap.count==10,"stock stays at ten for overflow refusal witness");
    bool capacity_refused=false;
    try { draw(eleven); }
    catch(const std::runtime_error &e) {
        if(std::string_view(e.what())!="Native field polygon exceeds its source workspace") throw;
        capacity_refused=true;
    }
    check(capacity_refused && std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0x5a;}),
          "workspace overflow cannot fall back or reach the packet writer");
    player.movie_packet();
    same(classic,draw(crossing));
    same(bank_limited(crossing,true,0,grass,1),bank_limited(crossing,false,0,grass,1));
    check(!std::memcmp(planes.data(),g_ram+camera+1024,planes.size()),"camera clip planes unchanged");
    check(ld32(0xa77b74)==0x44800000 && ld32(0xa77b7c)==0xc4800000,"retail constants unchanged");

    // The authored case initializes a real record, including its RGBA. Keep
    // earlier handwritten controls on their unchanged record initialization.
    player.finish_frame(1);check(player.begin_frame(2),"ordinary authored field frame");
    const unsigned viola=viola_list+96, grass_descriptor=textures+320*grass;
    check(viola==0x4ba2b0 && ld16(ld32(viola))==grass,"retail Viola field floor descriptor");
    register_units(gen::native_units,std::size(gen::native_units));
    auto author=cpu();author.r[4].w[0]=list;author.r[5].w[0]=1;author.r[6].w[0]=1;author.r[7].w[0]=viola;
    st16(grass_descriptor+18,7);st16(grass_descriptor+20,7);
    at1_scene_lists::author_fields(author,0x159fc4,0);
    check(author.pc==0x100000 && ld32(list)==viola && !ld32(list+368),"production field_quad generated the source record");
    at1_geometry::consumer=observe_floor;
    auto pose=[&](float pan,bool stock=false) {
        field_draws.clear();
        return draw({},stock,0,0,0,1,grass,false,false,1.f,false,false,false,false,0,0,false,&pan);
    };
    const auto lhs=pose(0);

    check(lhs.count==4 && field_draws.size()==2 && field_draws[0].header.family==unsigned(at1_geometry::Family::floor),
          "normal Viola floor yields exactly two typed ordered sources");
    const auto a=field_draws[0];
    const auto rhs=pose(1);
    check(rhs.count==4 && field_draws.size()==2 && field_draws[0].motion_lifetime==a.motion_lifetime &&
          field_draws[0].motion_part==a.motion_part && field_draws[0].vertices[0].x!=a.vertices[0].x,
          "adjacent authored Viola floor poses preserve lifetime and move their actual positions");
    const auto original=pose(1,true);
    check(field_draws.empty() && original.count==rhs.count && original.draws[0][0].x==rhs.draws[0][0].x,
          "original stock geometry/texture comparison, no motion source");
    const auto left_clip=pose(-550);
    check(left_clip.count==4 && field_draws.size()==2,"left clip still produces four vertices");
    const auto before=field_draws[0];
    const auto right_clip=pose(450);
    check(right_clip.count==4 && field_draws.size()==2 && field_draws[0].motion_part==before.motion_part &&
          field_draws[0].motion_lifetime!=before.motion_lifetime,
          "equal vertex counts with different clipped edges cannot pair");
    at1_geometry::consumer=nullptr;
    std::cout << "native GS X16 retail ["<<cl<<','<<cr<<"], PLAYER ["<<wl<<','<<wr
              << "]; 5-vertex reservation, 10/11-slot limit, two banks and exact refusals passed\n";
}
