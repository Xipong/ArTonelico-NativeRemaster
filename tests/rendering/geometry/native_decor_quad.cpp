#include "ps2/generated.hpp"
#include "at1_widescreen.hpp"
#include "at1_scene_lists.hpp"
#include "at1_effect_graph_cut.hpp"
#include "at1_backdrop.hpp"
#include "at1_geometry.hpp"
#include "gs/gif.hpp"
#include "gs/gs.hpp"
#include "gs/gpu/gpu.hpp"
#include "gs/gpu/setup.hpp"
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
#include "decor_scene_visibility.inc"

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on = false;
std::uint32_t g_watch_base{}, g_watch_end{};
[[noreturn]] void unexpected(const std::source_location where=std::source_location::current()) {
    throw std::runtime_error(std::string(where.file_name())+':'+std::to_string(where.line())+": unexpected retail fixture boundary");
}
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
bool refill_in_place{};
unsigned refills{};
bool preempt(Cpu &c) {
    if (!refill_in_place) unexpected();
    ++refills;c.budget=9007;return false;
}
std::uint64_t now() { return 0; }
std::uint64_t frame_count() { return 0; }
std::uint64_t scheduled_at(int) { unexpected(); }
void schedule(int,std::uint64_t,std::function<void()>) { unexpected(); }
void breakpoint(Cpu&,std::uint32_t) { unexpected(); }
void bad_entry(Cpu&,std::uint32_t) { unexpected(); }
}
namespace ps2::hw { void intc_raise(unsigned) { unexpected(); } }
namespace ps2::vu { unsigned g_trace_vu1_pc; void trace_dump(const char *) { unexpected(); } }
namespace ps2::gs::queue { bool active() { return false; } }

namespace {
using namespace ps2;
constexpr unsigned camera=0x1900000, stage=0x1920000, list=stage+5*47216+160,
                   display=0xade9c0, texture_table=0xadeae0, sp=0x1e00000, gp=0xa7ea70;
constexpr unsigned clip_x=639u<<16, clip_y=447u<<16;
constexpr std::uint64_t tex0=0x7755;
constexpr std::uint64_t indexed=0x7755ull|(0x13ull<<20)|(8ull<<26)|(8ull<<30)|(1ull<<34)|(0x1c00ull<<37)|(1ull<<61);
std::uint64_t expected_tex0=tex0;
std::vector<std::uint64_t> clut_loads;
struct Triangle { std::array<gs::Vertex,3> v; bool classic, scene; };
std::vector<Triangle> triangles;
std::vector<at1_geometry::Draw> motion;
bool accept_motion{};
bool observe_motion(const gs::State &s,const at1_geometry::Draw &d) {
    if(s.ctx[(d.header.prim>>9)&1u].tex0!=d.header.tex0) throw std::runtime_error("motion read another TEX0");
    if((d.header.tex0>>61) && (clut_loads.empty() || clut_loads.back()!=d.header.tex0))
        throw std::runtime_error("motion was offered before its palette load");
    motion.push_back(d);
    return accept_motion;
}
float output_x_scale=.75f;
void check(bool result, const char *msg) { if (!result) throw std::runtime_error(msg); }
unsigned bits(float v) { return std::bit_cast<unsigned>(v); }
Reg128 vec(float x,float y,float z,float w) { Reg128 r{};r.w[0]=bits(x);r.w[1]=bits(y);r.w[2]=bits(z);r.w[3]=bits(w);return r; }
void identity(unsigned at) {
    for(unsigned i=0;i<4;++i) {Reg128 row{};row.w[i]=bits(1);st128(at+i*16,row);}
}
}

namespace ps2::gs::gpu {
Mode g_current_mode=Mode::primary;
void draw(const State &s,const Vertex *v,int count) {
    check((s.prim&7u)==5 && count==3,"original GIF triangle fan");
    const auto &ctx=s.ctx[(s.prim>>9)&1u];
    check(ctx.tex0==expected_tex0 && ctx.scissor==(std::uint64_t(clip_y)<<32|clip_x), "original TEX0 and untouched SCISSOR");
    std::uint32_t rec[28]{};int box[4]{};
    check(prim_setup::triangle(rec,box,v,1728*16,1824*16,1,clip_x,clip_y,false,false), "nondegenerate projected triangle");
    std::uint32_t setup[12]{};setup[2]=10;setup[3]=1;setup[10]=clip_x;setup[11]=clip_y;
    auto &view=scene_witness::live::scene_output;
    view={1920,1080,640,448,true,output_x_scale};
    const bool wide=scene_witness::scene_unclipped_visible(setup,rec,0,nullptr);
    view.x_scale=1.f;
    check(!scene_witness::scene_unclipped_visible(setup,rec,0,nullptr),"native SC off in 4:3 fallback");
    view.x_scale=0.625f;
    setup[10]|=1;
    check(!scene_witness::scene_unclipped_visible(setup,rec,0,nullptr),"explicit scissor ownership retained");
    triangles.push_back({{v[0],v[1],v[2]},box[0]<=box[2] && box[1]<=box[3],wide});
}
bool draw_native_qmap_kick(const State &, const Vertex *, int, const atlas_dma::Kick *,
                           const atlas_dma::quad_kick::Endpoint &) { unexpected(); }
bool draw_title_sprite(const State &, const Vertex *, int) { unexpected(); }
bool draw_authored_rgb24_band(const State &, const Vertex *, std::span<const std::uint8_t>) { unexpected(); }
bool pull_native_capture_page(std::uint8_t *, unsigned, unsigned) { unexpected(); }
void consume_title_sprite(const State &, const Vertex *) { unexpected(); }
void load_clut(std::uint64_t material,std::uint64_t) { clut_loads.push_back(material); }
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
bool use_original;
int source_result=-2;
void decor_branch_probe(Cpu &c) {
    if (source_result!=-2) c.r[2].sd[0]=source_result;
}
void unit_0015(Cpu&,unsigned,unsigned);
void original_unit_0015(Cpu&,unsigned,unsigned);
void unit_0016(Cpu&,unsigned,unsigned);
void unit_0037(Cpu&,unsigned,unsigned);
void unit_0003(Cpu&,unsigned,unsigned);
void unit_0001(Cpu&,unsigned,unsigned);
void unit_0004(Cpu& c,unsigned e,unsigned) {check(e==254 && c.pc==0,"stage common colour boundary");c.pc=c.r[31].w[0];}
void unit_0005(Cpu&,unsigned,unsigned) { unexpected(); }
void unit_000B(Cpu& c,unsigned e,unsigned) {
    check(e==373 && c.r[31].w[0]==0x1ddb54u && c.r[4].w[0]<list, "unselected groups' parallax bookkeeping");
    c.pc=c.r[31].w[0];
}
void unit_0090(Cpu&,unsigned,unsigned) { unexpected(); }
void stage_state_setup(Cpu &c) {
    check(c.r[4].w[0]==display || c.r[4].w[0]==display+0x400, "controlled stage GS state setup");
    c.pc=c.r[31].w[0];
}
bool allow_rollover{};
unsigned flush_steps{}, flushed_qwc{}, material_calls{};
void unit_008F(Cpu &c,unsigned entry,unsigned) {
    check(allow_rollover,"unexpected source bank rotation");
    if (entry==253u) check(flush_steps++==0 && c.r[31].w[0]==0x106980u,"original DMA sync");
    else if (entry==132u) check(flush_steps++==1 && c.r[31].w[0]==0x10698cu,"original GS sync");
    else {
        check(entry==239u && flush_steps++==3 && c.r[31].w[0]==0x1069ccu,"one original DMA submit");
        const auto index=ld32(display+64);
        flushed_qwc=c.r[6].w[0];
        check(c.r[5].w[0]==0x80000000u+8192u*index &&
              flushed_qwc==(ld32(display)-ld32(display+4))/16u,"original DMA address and count");
    }
    c.pc=c.r[31].w[0];
}
void unit_008B(Cpu &c,unsigned entry,unsigned) {
    check(allow_rollover && entry==123u && flush_steps++==2 && c.r[31].w[0]==0x106994u,
          "original finish sync before DMA submit");
    c.pc=c.r[31].w[0];
}
void resolve_material(Cpu &c,unsigned entry) {
    check(c.r[4].w[0]==display && c.r[5].w[0]<0x8000u,"original material selector");
    const auto texture=texture_table+320u*c.r[5].w[0];
    ++material_calls;
    if(entry==92u) {
        check(ld32(texture)&0x80000000u,"original pending texture call");
        st32(texture,32);
    } else {
        check(entry==108u && ld16(texture+304)!=ld16(texture+306),"original pending palette call");
        st16(texture+304,ld16(texture+306));
    }
    c.pc=c.r[31].w[0];
}
#include "native_decor_aot.inc"
}

void ps2::dispatch(Cpu &c,std::uint32_t,std::uint32_t depth) {
    if(c.pc==0x15b7f8) { at1_scene_lists::field_quad(c,c.pc,depth);return; }
    if(c.pc==0x10cb58) { c.pc=c.r[31].w[0];return; } // resident resource service at authoring time
    // The native decor list dispatches to the same original per-item setup
    // in both legs. The fixture switches only the original vs. hooked writer.
    if (c.pc==at1_scene_lists::decor.callback) {
        gen::unit_0016(c,gen::decor_callback_entry,depth);
        return;
    }
    if(c.pc==at1_scene_lists::backdrop.callback) { gen::unit_0016(c,157u,depth);return; }
    std::cerr<<"unexpected generated dispatch "<<std::hex<<c.pc<<'\n';unexpected();
}

namespace {
struct Result {
    std::vector<std::uint8_t> packet;
    std::vector<Triangle> draws;
    unsigned qwc;
    unsigned flush_steps,flushed_qwc,final_bank,material_calls,refills;
};
struct Options {
    bool stock=false, foreign=false, wrong_bank=false;
    unsigned prior=0, used=0, bank=0, kind=1;
    float shift=0, y=172, w=1, sx=.877f;
    int budget=100000;
    unsigned group=5;
    bool rollover=false,refill=false;
    unsigned unresolved=0;
    int source_result=-2; // test-only override of the completed projection return
    bool author=false,reuse=false,accept=false,split=false,direct=false;
    std::uint64_t material=tex0;
};
void set_record(unsigned at,unsigned record) {
    const unsigned material=ld32(record), slot=ld16(material);
    const auto x=static_cast<std::int16_t>(ld16(record+4)),y=static_cast<std::int16_t>(ld16(record+6));
    const unsigned width=ld16(material+10),height=ld16(material+12),poly=at+16;
    st32(at,record);st16(at+4,1);st32(poly,96);st32(poly+4,112);st32(poly+8,128);st32(poly+12,96);
    const float u0=ld16(material+2)/255.f, v0=ld16(material+4)/255.f;
    const float u1=ld16(material+6)/255.f, v1=ld16(material+8)/255.f;
    for(unsigned k=0;k<4;++k) {
        const bool right=k==1||k==2,bottom=k>=2;
        st128(poly+16+16*k,vec(right?u1:u0,bottom?v1:v0,1,0));
        st128(poly+176+16*k,vec(float(x)+float(right?width:0),float(y)+float(bottom?height:0),512,1));
    }
    st8(poly+336,4);st8(poly+338,0);st16(poly+340,slot);
}
Result run(std::vector<unsigned> records,Options o={}) {
    Cpu c{};gen::use_original=o.stock;gen::source_result=o.source_result;
    gen::allow_rollover=o.rollover;
    gen::flush_steps=gen::flushed_qwc=gen::material_calls=0;
    refill_in_place=o.refill;refills=0;
    c.r[4].w[0]=camera;c.r[5].w[0]=stage;c.r[29].w[0]=sp;c.r[28].w[0]=gp;c.r[31].w[0]=0x100000;
    c.budget=o.budget;c.vu0.vf[0]=vec(0,0,0,1);
    std::memset(g_spr,0x5a,kScratchpadSize);std::memset(g_ram+sp-1200,0x5a,1200);
    std::memset(g_ram+camera,0,1200);
    if(!o.reuse) std::memset(g_ram+stage,0,0x95000);
    const unsigned bank=kScratchpadBase+8192u*o.bank,start=bank+16*o.used;
    const unsigned d=display+(o.foreign?0x400u:0u);
    st32(camera,d);st32(d,start);st32(d+4,o.wrong_bank?bank^8192:bank);
    st32(d+48,o.prior);st32(d+64,o.bank);st32(d+100,0);
    st32(camera+656,1);st32(camera+660,1); // same active GS blending/test target
    st16(stage+0x88000+25764,61);st32(stage+0x88000+25760,6);
    identity(camera+16);identity(camera+80);identity(camera+144);
    identity(stage+o.group*47216+47280);
    st32(stage+o.group*47216+47336,bits(800)); // also the Z translation in this group's matrix
    // The actual stage caller forms the projection at +208 from +336..384.
    // It replaces the last column (+384) from the group's offset via +80.
    st128(camera+336,vec(o.sx,0,0,0));st128(camera+352,vec(0,.60f,0,0));
    st128(camera+368,vec(0,0,1,0));st128(camera+112,vec(0,0,0,0));
    st128(camera+128,vec(1728-351+o.shift,1824+o.y,0,o.w));
    const unsigned list_address=stage+o.group*47216+160;
    unsigned at=list_address;
    for (const auto record:records) {
        if(!o.author && !o.reuse) set_record(at,record);
        const unsigned texture=texture_table+320u*ld16(ld32(record));
        st32(texture,o.unresolved==1 ? 0x80000000u : 32u);st32(texture+4,16);st16(texture+16,o.kind);st16(texture+26,64);
        st64(texture+32,o.material);st16(texture+304,0);st16(texture+306,o.unresolved==2 ? 1 : 0);
        st16(texture+18,8);st16(texture+20,8);
        at+=368;
    }
    if(o.author) {
        Cpu a=c;
        a.r[4].w[0]=list_address;a.r[5].w[0]=1;a.r[6].w[0]=128;
        a.r[7].w[0]=records.front();a.r[8].w[0]=0;a.r[9].w[0]=unsigned(records.size()-1);
        a.budget=100000;
        at1_scene_lists::author_fields(a,0x159fc4,0);
        check(a.pc==c.r[31].w[0] && ld32(list_address)==records.front(), "native Viola field_quad author completed");
    }
    if(o.direct) {
        c.r[5].w[0]=list_address;
        c.vu0.vf[20]=vec(o.sx,0,0,0);c.vu0.vf[21]=vec(0,.60f,0,0);
        c.vu0.vf[22]=vec(0,0,1,0);c.vu0.vf[23]=vec(1728+64+o.shift,1824+100,512,1);
        gen::unit_0016(c,154u,0);
    } else gen::unit_0037(c,51,0);
    check(c.pc==0x100000 && c.r[29].w[0]==sp,"real stage and item call chain unwinds");
    const unsigned final_bank=ld32(d+4), packet_start=o.rollover ? final_bank : start;
    const unsigned end=ld32(d),size=end-packet_start;
    check(end>=packet_start && end<=final_bank+8192 && size%16==0,"packet writes stay in active bank");
    check(o.rollover ? gen::flush_steps==4 && final_bank==(bank^8192u) :
          !gen::flush_steps && (o.wrong_bank || final_bank==bank),
          "original source owns the selected scratch bank");
    for(unsigned i=0;i<kScratchpadSize;++i)
        if ((i<packet_start-kScratchpadBase || i>=end-kScratchpadBase) &&
            !(o.rollover && o.kind>=2 && i>=start-kScratchpadBase && i<start-kScratchpadBase+32))
            check(g_spr[i]==0x5a,"untouched bank/prefix/tail");
    triangles.clear();motion.clear();clut_loads.clear();accept_motion=o.accept;expected_tex0=o.material;
    at1_geometry::consumer=o.author||o.reuse ? observe_motion : nullptr;
    gif::render_reset();gs::g_state={};gs::g_state.prmodecont=1;
    gs::write(0x40,std::uint64_t(clip_y)<<32|clip_x);gs::write(0x18,1728ull*16|(1824ull*16<<32));
    gs::write(0x4c,10ull<<16);
    const auto *packet=g_spr+(packet_start-kScratchpadBase);
    if(size && o.split) { check(size>8*16,"split crosses a nonempty fan");gif::render(3,packet,8);gif::render(3,packet+8*16,size/16-8); }
    else if(size)gif::render(3,packet,size/16);
    at1_geometry::consumer=nullptr;
    return {{packet,packet+size},triangles,ld32(d+48),gen::flush_steps,gen::flushed_qwc,
            final_bank,gen::material_calls,refills};
}
}

int main(int argc,char **argv) {
    check(argc==2,"ELF argument");std::ifstream elf(argv[1],std::ios::binary);
    const std::vector<std::uint8_t> boot{std::istreambuf_iterator<char>(elf),std::istreambuf_iterator<char>()};
    check(boot.size()==9974324,"exact ELF");std::memcpy(g_ram+0x100000,boot.data()+0x1000,9938616);
    const auto first=ld32(0x887bf0+61*352+0xd0),left=first+2*48,center=first+3*48,right=first+9*48;
    check(first==0x4d87f0 && left==0x4d8850 && right==0x4d89a0 &&
          ld16(ld32(left))==0x4b7 && ld16(ld32(right))==0x4b7 && ld32(first+12*48)==0,"retail finite panel list");
    check(run({left,right}).packet.empty(),"original 4:3 cold path");
    auto &player=at1_widescreen::session();std::string error;
    check(player.bind_cold_boot(boot,error) && run({left,right}).packet.empty(),"no active frame");
    check(player.begin_frame(1),"frame ownership");
    const auto stock=run({left,center,right},{.stock=true}),wide=run({left,center,right});
    std::cout<<"packets="<<stock.packet.size()<<'/'<<wide.packet.size()<<", fans triangles="
             <<stock.draws.size()<<'/'<<wide.draws.size()<<std::endl;
    check(stock.draws.size()==2 && stock.packet.size()==15*16 && wide.draws.size()==6 && wide.packet.size()==45*16,
          "retail 4:3 rejects two, PLAYER emits both as original ordered 15-QW fans");
    check(std::equal(stock.packet.begin(),stock.packet.end(),wide.packet.begin()+15*16),"original center packet byte-identical and not duplicated");
    for(unsigned i=0;i<wide.draws.size();++i) {
        const auto &t=wide.draws[i];
        check(t.classic==(i>=2 && i<4),"actual triangle setup preserves canonical SCISSOR rejection");
        check(t.scene,"actual scene visibility accepts both outside-SCISSOR fans only in wide view");
        const auto m=ld32(i<2?left:i<4?center:right);
        for(const auto &v:t.v) {
            check(v.z==512 && std::abs(v.q-1)<.00001f,"unchanged depth and Q");
            check((std::abs(v.s-ld16(m+2)/255.f)<.00001f||std::abs(v.s-ld16(m+6)/255.f)<.00001f) &&
                  (std::abs(v.t-ld16(m+4)/255.f)<.00001f||std::abs(v.t-ld16(m+8)/255.f)<.00001f),"unchanged authored ST");
        }
    }
    check(run({left},{.prior=496,.used=496,.bank=1}).qwc==511,"near-capacity exact accounting");
    const auto left_rotated=run({left},{.prior=497,.used=497,.rollover=true});
    check(left_rotated.qwc==15 && left_rotated.draws.size()==2 && left_rotated.flushed_qwc==497,
          "side-only decoration survives original scratch rollover");
    const auto prefixed=run({right},{.prior=493,.used=493,.bank=1,.kind=2});
    check(prefixed.qwc==511 && prefixed.packet.size()==17*16 && prefixed.draws.size()==2,
          "original resident prefix charges 18 QW together with fan and stores 17");
    const auto right_rotated=run({right},{.prior=494,.used=494,.bank=1,.kind=2,.rollover=true});
    check(right_rotated.qwc==15 && right_rotated.draws.size()==2 && right_rotated.flushed_qwc==496,
          "source material prefix is flushed before the side fan rotates banks");
    check(run({left},{.prior=0,.used=499}).packet.empty(),"physical cursor overflow with accounting headroom");
    check(run({left},{.wrong_bank=true}).packet.empty() && run({right},{.foreign=true}).packet.empty(),"unknown physical bank/packet owner");
    check(run({left},{.kind=0}).packet.empty(),"unresolved material kept on original refusal");
    for(unsigned cycle=0;cycle<2;++cycle)for(const auto record:{left,right})
    for(unsigned bank=0;bank<2;++bank)for(unsigned kind:{1u,2u}) {
        const auto normal=run({record},{.bank=bank,.kind=kind});
        const auto rotated=run({record},{.prior=500,.used=500,.bank=bank,.kind=kind,
                                         .budget=cycle ? 190 : 100000,.rollover=true,.refill=cycle!=0});
        const auto prefix=kind>=2 ? 32u : 0u;
        check(rotated.packet.size()+prefix==normal.packet.size() && rotated.draws.size()==2 &&
              std::equal(rotated.packet.begin(),rotated.packet.end(),normal.packet.begin()+prefix),
              "both side decorations keep original geometry/material after either bank rolls over");
        for(unsigned pending:{1u,2u}) {
            const auto actual=run({record},{.bank=bank,.kind=kind,.budget=cycle ? 190 : 100000,
                                           .refill=cycle!=0,.unresolved=pending});
            check(actual.packet==normal.packet && actual.draws.size()==2 && actual.material_calls==1 &&
                  (!cycle || actual.refills),
                  "side-only decoration retains the source texture/CLUT continuation and scheduler refill");
        }
    }
    // Keep a real source quad just behind the old wide edge; the authored
    // writer may emit it, but neither raster gets a visible primitive.
    unsigned left_max = 0;
    for (unsigned fan = 0; fan < 2; ++fan)
        for (const auto &v : wide.draws[fan].v) left_max = std::max(left_max, unsigned(v.x));
    const float margin_shift = (1728.f - 180.f) - left_max / 16.f;
    const auto padded = run({left},{.shift=margin_shift});
    check(run({left},{.stock=true,.shift=margin_shift}).packet.empty() &&
          padded.draws.size()==2 &&
          std::none_of(padded.draws.begin(),padded.draws.end(),
                       [](const Triangle &t){return t.classic || t.scene;}),
          "padded culling keeps the real packet without widening raster visibility");
    check(run({left},{.shift=margin_shift-16.f}).packet.empty(),
          "a quad beyond the bounded apron remains culled");
    ::at1::camera::publish_x_scale(.5f);
    output_x_scale=.5f;
    const auto expanded=run({left},{.shift=margin_shift-16.f});
    check(expanded.draws.size()==2 && std::all_of(expanded.draws.begin(),expanded.draws.end(),
          [](const Triangle &t){return !t.classic && t.scene;}),
          "the same authenticated fan reaches both the expanded producer and the wider visible chart");
    ::at1::camera::publish_x_scale(1.f);
    check(run({left}).packet.empty(),"identity chart retains the source cull in an authenticated frame");
    ::at1::camera::publish_x_scale(.75f);
    output_x_scale=.75f;
    check(run({left},{.source_result=0}).packet==run({left}).packet &&
          run({center},{.source_result=-1}).packet==run({center}).packet,
          "completed native aperture does not depend on either legacy return");
    check(run({left},{.shift=margin_shift-16.f,.source_result=0}).packet.empty(),
          "authenticated outside bounds veto a stale source acceptance");
    check(run({left},{.shift=-350}).packet.empty() && run({right},{.shift=350}).packet.empty(),"wholly beyond wide horizontal viewport");
    unsigned center_min_y = 65535, center_max_y = 0;
    for (const auto &t : stock.draws) for (const auto &v : t.v) {
        center_min_y = std::min(center_min_y,unsigned(v.y));
        center_max_y = std::max(center_max_y,unsigned(v.y));
    }
    const float upper_shift = 172.f + 1824.f-78.f - center_max_y/16.f;
    const float lower_shift = 172.f + 1824.f+448.f+78.f - center_min_y/16.f;
    for (float y : {upper_shift,lower_shift}) {
        check(run({center},{.stock=true,.y=y}).packet.empty(),"stock Y-only cull");
        const auto padded_y = run({center},{.y=y});
        check(padded_y.draws.size()==2 && padded_y.packet.size()==15*16 &&
              std::none_of(padded_y.draws.begin(),padded_y.draws.end(),
                           [](const Triangle &t){return t.classic || t.scene;}),
              "both vertical apron edges keep finite source fans outside the actual raster");
    }
    unsigned left_max_y = 0, right_min_y = 65535;
    for (unsigned i = 0; i < 2; ++i) {
        for (const auto &v : wide.draws[i].v) left_max_y = std::max(left_max_y,unsigned(v.y));
        for (const auto &v : wide.draws[i+4].v) right_min_y = std::min(right_min_y,unsigned(v.y));
    }
    const float upper_left_y = 172.f + 1824.f-78.f - left_max_y/16.f;
    const float lower_right_y = 172.f + 1824.f+448.f+78.f - right_min_y/16.f;
    const auto upper_left = run({left},{.shift=margin_shift,.y=upper_left_y});
    const auto lower_right = run({right},{.y=lower_right_y});
    check(run({left},{.stock=true,.shift=margin_shift,.y=upper_left_y}).packet.empty() &&
          run({right},{.stock=true,.y=lower_right_y}).packet.empty() &&
          upper_left.draws.size()==2 && lower_right.draws.size()==2 &&
          std::none_of(upper_left.draws.begin(),upper_left.draws.end(),
                       [](const Triangle &t){return t.classic || t.scene;}) &&
          std::none_of(lower_right.draws.begin(),lower_right.draws.end(),
                       [](const Triangle &t){return t.classic || t.scene;}),
          "both corners accept precisely the original authored fans admitted by the apron");
    check(run({center},{.y=upper_shift-4}).packet.empty() && run({center},{.y=lower_shift+4}).packet.empty() &&
          run({left},{.shift=margin_shift-16,.y=upper_left_y}).packet.empty() &&
          run({center},{.y=lower_shift,.w=-1}).packet.empty() &&
          run({left},{.w=-1}).packet.empty(),"vertical apron, coordinate, and W refusals");
    check(run({right},{.sx=90}).packet.empty(),"unsigned packed-coordinate overflow remains rejected");
    std::vector<unsigned> all;
    for(unsigned i=0;i<12;++i) all.push_back(first+48*i);
    const auto stock_list=run(all,{.stock=true}),wide_list=run(all);
    check(stock_list.packet.size()==6*15*16 && wide_list.packet.size()==10*15*16 &&
          stock_list.draws.size()==12 && wide_list.draws.size()==20,
          "finite retail list emits exactly six classic and ten padded-wide quads");
    // The 64px cull apron admits records 1 and 10 as well as the visible
    // fringes 2 and 9. Match complete original-writer packets by their source
    // record; the old six no longer start at a one-packet fixed offset.
    std::vector<std::uint8_t> ordered_stock,ordered_wide;
    for(unsigned i=0;i<all.size();++i) {
        const auto original=run({all[i]},{.stock=true}),native=run({all[i]});
        const bool classic_visible=i>=3 && i<=8, padded_visible=i>=1 && i<=10;
        check(original.packet.size()==(classic_visible?15*16:0) &&
              native.packet.size()==(padded_visible?15*16:0),
              "individual source records retain exact classic and bounded-apron admission");
        if(classic_visible)
            check(original.packet==native.packet,"every original visible packet remains byte-identical");
        if(i==1 || i==10)
            check(native.draws.size()==2 &&
                  std::none_of(native.draws.begin(),native.draws.end(),
                               [](const Triangle &t){return t.classic || t.scene;}),
                  "extra apron records remain outside the actual raster viewport");
        ordered_stock.insert(ordered_stock.end(),original.packet.begin(),original.packet.end());
        ordered_wide.insert(ordered_wide.end(),native.packet.begin(),native.packet.end());
    }
    check(stock_list.packet==ordered_stock && wide_list.packet==ordered_wide,
          "every accepted packet retains its bytes and source-list order without duplication");
    const auto sky=ld32(0x887bf0+13*352+0x1c);
    for (const float shift : {306.f, 320.f, 334.f}) {
        const auto classic=run({sky,sky+48},{.stock=true,.shift=shift,.group=0});
        auto panorama=run({sky,sky+48},{.shift=shift,.group=0});
        const auto decor=run({sky,sky+48},{.shift=shift});
        check(classic.draws.size()==4 && decor.draws.size()==4 && panorama.draws.size()==6,
              "only the first far-panorama fan produces a side extension");
        check(panorama.qwc==classic.qwc && panorama.packet.size()==classic.packet.size(),
              "panorama preserves original fan sizing and bank ownership");
        std::uint64_t tag;
        std::memcpy(&tag,panorama.packet.data()+32,8);
        check(tag==(at1_backdrop::fan_tag | at1_backdrop::extend_left),"policy on the original tag");
        tag=at1_backdrop::fan_tag;
        std::memcpy(panorama.packet.data()+32,&tag,8);
        check(panorama.packet==classic.packet && decor.packet==classic.packet,
              "source extension changes no original register or vertex bytes");
        const auto edge=classic.draws[0].v[0].x;
        for (unsigned t=0;t<2;++t) {
            const auto &reflection=panorama.draws[t+2];
            check(!reflection.classic && reflection.scene,"reflected triangle only reaches wide target");
            for (const auto &v:reflection.v) {
                bool found=false;
                for (const auto &s:classic.draws[t].v)
                    found |= v.x+s.x==2u*edge && v.y==s.y && v.z==s.z && v.s==s.s && v.t==s.t && v.q==s.q;
                check(found,"side artwork keeps the original projected sample scale and depth");
            }
        }
    }
    const auto viola_decor=ld32(0x887bf0+13*352+0x40);
    check(viola_decor==0x4ba3a0 && ld16(ld32(viola_decor))==0x399 && sky==0x4ba310,
          "real Viola decor and panorama descriptors");
    const auto left_pose=run({viola_decor},{.shift=320,.author=true,.accept=true,.material=indexed});
    check(motion.size()==2 && left_pose.draws.empty() && clut_loads==std::vector<std::uint64_t>{indexed},
          "two typed decor triangles, one ordered indexed material load, no stock raster");
    const auto stable=motion;
    check(stable[0].header.family==unsigned(at1_geometry::Family::decor) &&
          stable[1].motion_part==stable[0].motion_part+1 && stable[0].motion_lifetime,
          "actual source list identity and exact ordered triangle parts");
    const auto right_pose=run({viola_decor},{.bank=1,.shift=321,.reuse=true,.accept=true,.material=indexed});
    check(motion.size()==2 && right_pose.draws.empty() && motion[0].motion_part==stable[0].motion_part &&
          motion[0].motion_lifetime==stable[0].motion_lifetime && motion[0].vertices[0].x!=stable[0].vertices[0].x,
          "camera motion and scratch bank rotation preserve the source instance");
    const auto original=run({viola_decor},{.stock=true,.bank=1,.shift=321,.reuse=true,.material=indexed});
    check(motion.empty() && original.draws.size()==2 && clut_loads==std::vector<std::uint64_t>{indexed},
          "unchanged original writer/GS control");
    namespace field=at1_backdrop::field_motion;
    auto unstamped=right_pose.packet;
    check(unstamped.size()==original.packet.size() && unstamped.size()==15*16,
          "decor uses the original packet length and fan position");
    std::uint64_t tag;
    std::memcpy(&tag,unstamped.data()+32,8);tag&=~field::flag;
    std::memcpy(unstamped.data()+32,&tag,8);
    for(unsigned i=0;i<field::words*4;++i) unstamped[32+field::rgba_lane(i)]=original.packet[32+field::rgba_lane(i)];
    check(unstamped==original.packet,"typed hint changes only ignored lanes of the same stock packet");
    const auto split=run({viola_decor},{.bank=1,.shift=321,.reuse=true,.accept=true,.split=true,.material=indexed});
    check(motion.empty() && split.draws.size()==2 && split.qwc==original.qwc && split.packet.size()==original.packet.size(),
          "incomplete PATH3 fan never transfers a partial motion identity");
    const auto fallback=run({viola_decor},{.bank=1,.shift=321,.reuse=true,.material=indexed});
    check(motion.size()==2 && fallback.draws.size()==2,"refused render owner falls back exactly once per kick");
    for(unsigned t=0;t<2;++t)for(unsigned i=0;i<3;++i) {
        const auto &a=motion[t].vertices[i];const auto &b=original.draws[t].v[i];
        check(a.x==float(b.x)/16 && a.y==float(b.y)/16 && a.z==b.z && a.u==b.s && a.v==b.t && a.q==b.q && a.fog==b.f,
              "stock triangle order, STQ, fog and exact depth match");
    }
    run({viola_decor},{.shift=320,.author=true,.accept=true,.material=indexed});
    check(motion.size()==2 && motion[0].motion_part==stable[0].motion_part &&
          motion[0].motion_lifetime!=stable[0].motion_lifetime,
          "native author rebuilding an identical record revokes the old lifetime");
    const auto side=run({sky,sky+48},{.shift=320,.group=0,.author=true,.accept=true});
    check(motion.size()==6 && side.draws.empty() && motion[2].motion_part==motion[0].motion_part+8 &&
          motion[0].header.family==unsigned(at1_geometry::Family::backdrop) &&
          motion[4].motion_part!=motion[0].motion_part && motion[4].header.family==unsigned(at1_geometry::Family::backdrop),
          "ordinary Viola panorama retains exact reflection, parts and list order without double raster");
    scratch_revision::invalidate();
    const auto reset=run({sky,sky+48},{.shift=320,.group=0,.reuse=true,.accept=true});
    check(motion.empty() && reset.draws.size()==6,"reset revokes stale source lifetimes, not stock reflection");
    const auto direct=run({sky},{.author=true,.accept=true,.direct=true});
    check(motion.size()==2 && direct.draws.empty() && motion[0].header.family==unsigned(at1_geometry::Family::backdrop),
          "ordinary 0x15b640 list and 0x157614 backdrop writer use the real stock fan boundary");
    const auto raw_backdrop=run({sky},{.stock=true,.reuse=true,.direct=true});
    check(motion.empty() && raw_backdrop.draws.size()==2 && raw_backdrop.qwc==direct.qwc,
          "unchanged backdrop control has exactly the same two raster kicks and QWC");
    player.finish_frame(1);check(player.begin_frame(2),"movie frame");player.movie_packet();
    check(run({left,right}).packet.empty(),"movie fallback untouched");
    std::cout<<"retail decorative quad: original/PLAYER 15/45 QW; ordered center and both authored fringes, classic SCISSOR, UV, refusal controls PASS\n";
}
