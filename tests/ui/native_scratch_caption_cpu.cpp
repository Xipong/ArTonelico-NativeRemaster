// Actual retail sprite/resource bodies; native sink is a controlled boundary.
#include "caption_impl.inc"
#include "../dma_fixture_boundaries.hpp"
#include "at1_q38_source.hpp"
#include "at1_atlas_dma.hpp"
#include "at1_qmap_atlas.hpp"
#include "at1_system_menu.hpp"
#include "ps2/mmi.hpp"
#include "ps2/system.hpp"
#include "at1_model_transport.hpp"
#include "at1_scene_capture.hpp"
// Localize existing formatting warnings in the real dormant HSE observer;
// keep the fixture and extracted DMA body under the unchanged -Werror gate.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "at1_hse_dma_hooks.hpp"
#pragma GCC diagnostic pop
#include <iostream>
#include <cstring>
#include <stdexcept>
namespace ps2 {
Options g_options{};
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};bool g_watch_on=false;
unsigned g_watch_base=0,g_watch_end=0,polls=0;
bool preempt(Cpu&){++polls;return false;}
void watch_hit(unsigned,unsigned,const char*){}
std::uint8_t slow_ld8(unsigned){throw std::runtime_error("slow byte read");}
std::uint16_t slow_ld16(unsigned){throw std::runtime_error("slow half read");}
std::uint32_t slow_ld32(unsigned);
std::uint64_t slow_ld64(unsigned){throw std::runtime_error("slow wide read");}
void slow_st16(unsigned,std::uint16_t){throw std::runtime_error("slow half store");}
void slow_st32(unsigned,std::uint32_t);
void slow_st64(unsigned,std::uint64_t){throw std::runtime_error("slow wide store");}
inline void set32(Reg128&r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
}
namespace ps2::at1_widescreen {
// Native projection is outside this source fixture. Return values deliberately
// differ in the wide case, but both AOT bodies must discard those observations.
unsigned shift=0;
bool wide_party=false;
struct Session {
    std::uint64_t party_panel_xyz(const Cpu &,unsigned sprite,std::uint64_t v) {
        return wide_party && at1_battle_hud::panel(0x1800000u-96,sprite)
            ? at1_battle_hud::right_xyz(v) : v+shift;
    }
    void hud_panel_store(const Cpu &,unsigned,unsigned,std::uint64_t){} // no window HUD in this fixture
};
Session &session(){static Session s;return s;}
}
// This leaf fixture has no active System page; its canonical UI observer is inert.
namespace ps2::at1_system_menu { void observe_root_sprite(Cpu &,const PageBinding &){} }
constexpr ps2::at1_system_menu::PageBinding at1_system_page_binding{};
namespace ps2::gif {
std::vector<std::uint8_t> last_bytes;unsigned deliveries=0,native_deliveries=0;
at1::native_packets::Message last_message;
void transfer(int,const std::uint8_t*d,unsigned n){++deliveries;last_bytes.assign(d,d+n*16);}
void transfer_hse(const std::uint8_t *data,unsigned qwc,std::span<const at1_scene_capture::hse_gif::Claim>) {
    transfer(3,data,qwc); // controlled GIF boundary; the real consumer has its own regression
}
void transfer_native(const at1::native_packets::Message&m){++native_deliveries;last_message=m;transfer(3,m.packet.data(),m.qwc);}
void transfer_scene(const at1_scene_provenance::Message&){throw std::runtime_error("unexpected scene transfer");}
void transfer_atlas(const atlas_dma::Message&){throw std::runtime_error("unexpected atlas transfer");}
void transfer_q38(const std::uint8_t *,unsigned,const q38_source::Receipt &){throw std::runtime_error("unexpected Q38 transfer");}
}
namespace ps2::vif { void transfer(int,const std::uint8_t*,unsigned){throw std::runtime_error("unexpected VIF");} }
namespace ps2::dma_test {
struct Channel{unsigned sadr=0,chcr=0;};Channel g_ch[10];
const std::uint8_t*source(unsigned a){return a&0x80000000u?g_spr+(a&16383):g_ram+(a&(kRamSize-16));}
void model_marker(std::optional<at1::model_transport::Marker>){throw std::runtime_error("unexpected model marker");}
#include "actual_dma.inc"
}
namespace ps2 {
std::array<unsigned,16> io{};
std::uint32_t slow_ld32(unsigned a){if(a<0x1000a000||a>=0x1000a040)throw std::runtime_error("unexpected IO read");return io[(a-0x1000a000)/4];}
void slow_st32(unsigned a,unsigned v){
 if(a<0x1000a000||a>=0x1000a040)throw std::runtime_error("unexpected IO");
 io[(a-0x1000a000)/4]=v;
 if(a==0x1000a000){dma_test::g_ch[2].chcr=v;if(v&256)dma_test::deliver(2,io[4],io[8]);}
}
}
#include "caption_packet_aot.inc"
namespace {
unsigned submits=0;bool reject=false;at1::native_ui::Canvas last;
bool submit(const at1::native_ui::Canvas &c){if(!at1::native_ui::valid(c))throw std::runtime_error("invalid canvas");++submits;last=c;return !reject;}
template<class T>void put(unsigned p,T v){ps2::store(ps2::g_ram+p,v);}
}
int main(int argc,char**argv){try{
 using namespace ps2;using namespace at1_texture_labels;unsigned checks=0,cases=0,accepted=0,claims=0;
 auto check=[&](bool b){++checks;if(!b)throw std::runtime_error("scratch check "+std::to_string(checks)+" case "+std::to_string(cases));};
 std::vector<at1::native_ui::Canvas> captures;
 check(argc==3 || argc==4);std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});
 std::memcpy(g_ram+0x100000,elf.data()+4096,elf.size()-4096);std::string error;
 check(load_catalog(argv[2],at1_texture_label_binding,error));at1::native_ui::install(submit,nullptr);
 const auto pc_font=at1::native_ui::pc_caption_rasterizer.load();check(pc_font!=nullptr);
 for(unsigned i=0;i<161;++i){at1::native_ui::Glyph g;check(pc_font(scalar(i),g));check(g.advance>0 && g.advance<=24);check(bool(g.high));}
 at1::native_ui::Glyph untouched;untouched.advance=99;check(!pc_font(U'漢',untouched) && untouched.advance==99);

 const unsigned outer=0x1800000,ctx=0x1700000;
 put(0x56e288,0x3f800000u);put(0x56e28c,0x3f800000u);put(0xa7a778,0x3f80000080808080ull);put(0xa7a798,0x1234u);
 put(outer+2216,std::uint64_t(0x1163f4));put(outer+2256,std::uint64_t(0x11907c));put(0xade9a0,0x1000a000u);
 std::vector<std::uint8_t> before(kRamSize),expected(kRamSize);
 std::array<std::uint8_t,kScratchpadSize> before_spr{},expected_spr{};
 for(unsigned widget:{0x4a39a8u,0x4a2da8u,0x4a2f58u}){
  const bool command=widget==0x4a39a8;const unsigned count=command?10:8;
  put(outer+2272,std::uint64_t(command?0x2ba510:0x2b8d70));put(outer+(command?2312:2296),std::uint64_t(command?0x1cf1d0:0x2b9264));
  for(unsigned i=0;i<count;++i)for(unsigned bank=0;bank<2;++bank)for(unsigned mode=0;mode<7;++mode)for(unsigned batched=0;batched<3;++batched){
   ++cases;at1::native_packets::reset();const unsigned base=kScratchpadBase+bank*8192;
   put(widget+8,std::uint16_t(i));const unsigned sprite=ld32(widget)+20*i;const unsigned slot=0xadeae0+unsigned(ld16(sprite))*320;
   put(slot,std::int32_t(64));put(slot+16,std::uint16_t(0));put(slot+26,std::uint16_t(64));put(slot+32,0x123400ull);
   put(ctx,base);put(ctx+4,base);put(ctx+48,0u);put(ctx+64,bank);put(ctx+100,0);
   put(outer-16,std::uint64_t(0x118b90));put(at1_texture_label_binding.global_pointer-17172,100u);
   Cpu c{};c.budget=100000;c.r[28].d[0]=at1_texture_label_binding.global_pointer;
   c.r[29].d[0]=outer-32;c.r[31].d[0]=0x114a70;c.r[21].d[0]=widget;c.r[23].d[0]=ctx;
   c.r[22].d[0]=1828*16;c.r[30].d[0]=1924*16;c.r[4].d[0]=ctx;c.r[5].d[0]=sprite;
   c.r[6].d[0]=c.r[22].d[0]+std::int16_t(ld16(widget+4))*16;c.r[7].d[0]=c.r[30].d[0]+std::int16_t(ld16(widget+6))*16;
   // Prefix/suffix are actual retail producer calls, not fabricated GIF tags.
   // Only the middle invocation carries the native hook.
   std::memcpy(before.data(),g_ram,kRamSize);std::memcpy(before_spr.data(),g_spr,kScratchpadSize);
   if(batched){auto prefix=c;caption_aot::run_original(prefix);}
   auto original=c;caption_aot::run_original(original);if(batched){auto suffix=c;caption_aot::run_original(suffix);}
   std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(expected_spr.data(),g_spr,kScratchpadSize);
   std::memcpy(g_ram,before.data(),kRamSize);std::memcpy(g_spr,before_spr.data(),kScratchpadSize);scratch_revision::invalidate();
   if(batched){auto prefix=c;if(batched==2)caption_aot::run_native(prefix);else caption_aot::run_original(prefix);}
   auto native=c;caption_aot::run_native(native);if(batched){auto suffix=c;if(batched==2)caption_aot::run_native(suffix);else caption_aot::run_original(suffix);}
   const auto selected=base+(batched?80:0);
   check(!std::memcmp(&original,&native,sizeof c));check(!std::memcmp(expected.data(),g_ram,kRamSize));check(!std::memcmp(expected_spr.data(),g_spr,kScratchpadSize));check(submits==0);
   if(mode==1)st8(selected+33,ld8(selected+33)); // identical-write ABA
   if(mode==2)at1::native_packets::discard_pending(); // preempt boundary
   if(mode==3)at1::native_packets::reset(); // save/load boundary
   if(mode==4)put(ctx+100,-1); // real skipped-flush branch
   if(mode==5)scratch_revision::invalidate(); // reset/reload
   if(mode==6){st8(selected+79,ld8(selected+79)^1);expected_spr[selected-kScratchpadBase+79]^=1;} // untouched NOP byte still invalidates
   native.r[4].d[0]=ctx;native.r[31].d[0]=0x123456;const auto previous=gif::native_deliveries;
   caption_aot::unit_0001(native,259,0);
   check(ld32(ctx+64)==(bank^1));check(ld32(ctx)==kScratchpadBase+(bank^1)*8192);check(ld32(ctx+4)==ld32(ctx));check(ld32(ctx+48)==0);
   const unsigned expected_claims=mode==0?(batched==2?3:1):batched==2&&(mode==1||mode==6)?2:0;
   check(gif::native_deliveries-previous==(expected_claims?1u:0u));
   if(expected_claims){++accepted;claims+=expected_claims;check(gif::last_message.claim_count==expected_claims);
    check(gif::last_bytes.size()==(batched?240u:80u));check(!std::memcmp(gif::last_bytes.data(),expected_spr.data()+bank*8192,gif::last_bytes.size()));
    st8(base+33,ld8(base+33)^1); // queued copy is independent of later guest reuse
    for(unsigned n=0;n<expected_claims;++n){
     const auto &claim=gif::last_message.claims[n];
     const unsigned offset=batched==2?(expected_claims==2?n*160:n*80):(batched?80:0);
     check(claim.offset==offset);at1::native_ui::Canvas canvas;
     const auto bytes=std::span<const std::uint8_t,80>(gif::last_message.packet.data()+claim.offset,80);
     check(at1::native_packets::take(claim.token,bytes,canvas));check(canvas.textured_state && at1::native_ui::valid(canvas));
     if(!batched)captures.push_back(canvas);
     check(!at1::native_packets::take(claim.token,bytes,canvas));
    }
   }
   for(const auto &bank_pending:at1::native_packets::pending)check(bank_pending.empty());
  }
 }
 // All 26 source-bound name/command rows accumulated before one natural
 // original flush owner call, not one flush per label. Resource helpers and
 // packet production remain the actual retail bodies on both sides.
 for(unsigned bank=0;bank<2;++bank){
  ++cases;at1::native_packets::reset();
  const unsigned base=kScratchpadBase+bank*8192;
  put(ctx,base);put(ctx+4,base);put(ctx+48,0u);put(ctx+64,bank);put(ctx+100,0);
  std::memcpy(before.data(),g_ram,kRamSize);std::memcpy(before_spr.data(),g_spr,kScratchpadSize);
  auto run_pass=[&](bool native){std::vector<Cpu> results;
   for(unsigned widget:{0x4a39a8u,0x4a2da8u,0x4a2f58u}){
    const bool command=widget==0x4a39a8;
    put(outer+2272,std::uint64_t(command?0x2ba510:0x2b8d70));put(outer+(command?2312:2296),std::uint64_t(command?0x1cf1d0:0x2b9264));
    for(unsigned i=0;i<(command?10u:8u);++i){
     put(widget+8,std::uint16_t(i));const unsigned sprite=ld32(widget)+20*i,slot=0xadeae0+unsigned(ld16(sprite))*320;
     put(slot,std::int32_t(64));put(slot+16,std::uint16_t(0));put(slot+26,std::uint16_t(64));put(slot+32,0x123400ull);
     put(outer-16,std::uint64_t(0x118b90));put(at1_texture_label_binding.global_pointer-17172,100u);
     Cpu c{};c.budget=100000;c.r[28].d[0]=at1_texture_label_binding.global_pointer;
     c.r[29].d[0]=outer-32;c.r[31].d[0]=0x114a70;c.r[21].d[0]=widget;c.r[23].d[0]=ctx;
     c.r[22].d[0]=1828*16;c.r[30].d[0]=1924*16;c.r[4].d[0]=ctx;c.r[5].d[0]=sprite;
     c.r[6].d[0]=c.r[22].d[0]+std::int16_t(ld16(widget+4))*16;c.r[7].d[0]=c.r[30].d[0]+std::int16_t(ld16(widget+6))*16;
     if(native)caption_aot::run_native(c);else caption_aot::run_original(c);results.push_back(c);
    }
   }return results;
  };
  const auto original=run_pass(false);std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(expected_spr.data(),g_spr,kScratchpadSize);
  std::memcpy(g_ram,before.data(),kRamSize);std::memcpy(g_spr,before_spr.data(),kScratchpadSize);scratch_revision::invalidate();
  const auto native=run_pass(true);check(native.size()==26 && original.size()==26);
  check(!std::memcmp(native.data(),original.data(),26*sizeof(Cpu)));check(!std::memcmp(expected.data(),g_ram,kRamSize));check(!std::memcmp(expected_spr.data(),g_spr,kScratchpadSize));
  check(ld32(ctx+48)==130);Cpu flush=native.back();flush.r[4].d[0]=ctx;flush.r[31].d[0]=0x123456;
  const auto previous=gif::native_deliveries;caption_aot::unit_0001(flush,259,0);
  check(gif::native_deliveries==previous+1);check(gif::last_message.claim_count==26);check(gif::last_bytes.size()==2080);
  check(!std::memcmp(gif::last_bytes.data(),expected_spr.data()+bank*8192,2080));
  for(unsigned n=0;n<26;++n){const auto &claim=gif::last_message.claims[n];check(claim.offset==n*80);at1::native_ui::Canvas canvas;
   check(at1::native_packets::take(claim.token,std::span<const std::uint8_t,80>(gif::last_message.packet.data()+claim.offset,80),canvas));check(at1::native_ui::valid(canvas));}
  ++accepted;claims+=26;
 }
 // Real sprite production for the separate heading and HP/MP labels, plus
 // the same party-name producer with discarded right-anchor observer returns.
 struct Extra { unsigned widget, width, height, caller; bool party; };
 for(const auto &e : {Extra{0x4a3a38,83,40,0x1e6eb0,false}, Extra{0x4a2dd8,26,14,0x2b8d70,true},
                      Extra{0x4a2f88,26,14,0x2b8d70,true}, Extra{0x4a30a8,28,14,0x2b8d70,true},
                      Extra{0x4a2da8,64,18,0x2b8d70,true}, Extra{0x4a2f58,64,18,0x2b8d70,true}}) {
  for(bool wide : {false,true}) {
   if(wide && !e.party) continue;
   ++cases; at1::native_packets::reset();  at1_widescreen::wide_party=wide;
   const auto base=kScratchpadBase+8192;
   put(ctx,base);put(ctx+4,base);put(ctx+48,0u);put(ctx+64,1u);put(ctx+100,0);
   put(at1_texture_label_binding.global_pointer-32400+4,0x80002000u);
   put(outer+2272,std::uint64_t(e.caller));
   put(outer+2296,std::uint64_t(0x2b9264));put(outer+2368,std::uint64_t(0x1cf4a0));
   put(e.widget+8,std::uint16_t(0));
   const unsigned sprite=ld32(e.widget),slot=0xadeae0+unsigned(ld16(sprite))*320;
   put(slot,std::int32_t(64));put(slot+16,std::uint16_t(0));put(slot+26,std::uint16_t(64));put(slot+32,0x123400ull);
   put(outer-16,std::uint64_t(0x118b90));put(at1_texture_label_binding.global_pointer-17172,100u);
   Cpu c{};c.budget=100000;c.r[28].d[0]=at1_texture_label_binding.global_pointer;
   c.r[29].d[0]=outer-32;c.r[31].d[0]=0x114a70;c.r[21].d[0]=e.widget;c.r[23].d[0]=ctx;
   c.r[22].d[0]=(1728+519)*16;c.r[30].d[0]=(1824+350)*16;c.r[4].d[0]=ctx;c.r[5].d[0]=sprite;
   auto x0=c.r[6].d[0]=c.r[22].sd[0]+std::int16_t(ld16(e.widget+4))*16;
   const auto y0=c.r[7].d[0]=c.r[30].sd[0]+std::int16_t(ld16(e.widget+6))*16;
   auto x1=x0+e.width*16;
   std::memcpy(before.data(),g_ram,kRamSize);std::memcpy(before_spr.data(),g_spr,kScratchpadSize);
   auto original=c;caption_aot::run_original(original);
   std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(expected_spr.data(),g_spr,kScratchpadSize);
   std::memcpy(g_ram,before.data(),kRamSize);std::memcpy(g_spr,before_spr.data(),kScratchpadSize);scratch_revision::invalidate();
   auto native=c;caption_aot::run_native(native);
   check(!std::memcmp(&original,&native,sizeof c));check(!std::memcmp(expected.data(),g_ram,kRamSize));
   check(!std::memcmp(expected_spr.data(),g_spr,kScratchpadSize));check(ld32(ctx+48)==5);
   native.r[4].d[0]=ctx;native.r[31].d[0]=0x123456;const auto prev=gif::native_deliveries;
   caption_aot::unit_0001(native,0x106b6c,0); // live battle's second flush owner
   check(gif::native_deliveries==prev+1 && gif::last_message.claim_count==1);
   at1::native_ui::Canvas canvas;const auto claim=gif::last_message.claims[0];check(claim.offset==0);
   check(at1::native_packets::take(claim.token,std::span<const std::uint8_t,80>(gif::last_message.packet.data(),80),canvas));
   check(at1::native_ui::valid(canvas) && canvas.textured_state);
   check((canvas.texture_tail.xyz0&65535)==x0 && (canvas.texture_tail.xyz1&65535)==x1);
   check(canvas.x==int(x0/16)-1728 && canvas.width==(x1+15)/16-x0/16 &&
         canvas.y==int(y0/16)-1824 && canvas.height==e.height);
   check(std::any_of(canvas.rgba.begin(),canvas.rgba.end(),[](auto p){return p>>24;}));
   if(!e.party) {
    const auto mid=canvas.rgba.begin()+canvas.width*16*20;
    check(std::any_of(canvas.rgba.begin(),mid,[](auto p){return p>>24;}));
    check(std::any_of(mid,canvas.rgba.end(),[](auto p){return p>>24;}));
   }
   captures.push_back(std::move(canvas));
   ++accepted;++claims;
  }
 }
 at1_widescreen::wide_party=false;
 // The System heading is the shared title wrapper's centred atlas sprite.
 // Its writer can cross the budget deadline while emitting the final
 // straight-line 60 instructions, before this packet's original DMA runs.
 // A completed packet must not depend on the budget left at its metadata hook.
 for (unsigned bank : {0u,1u}) for (bool tight : {false,true}) {
  ++cases;
  constexpr unsigned widget=0x419760, sprite=0x411ce0, owner=0x1600100;
  const unsigned base=kScratchpadBase+bank*8192;
  put(widget+8,std::uint16_t(10));
  put(owner-100,0x418170u);put(owner,widget);put(owner+8,0u);
  put(owner+96,1u);put(owner+100,0x426c90u);put(owner+108,20u<<16|209u);
  put(outer-16,std::uint64_t(0x118b90));
  put(outer+2216,std::uint64_t(0x1163f4));put(outer+2224,std::uint64_t(owner));
  put(outer+2256,std::uint64_t(0x11907c));put(outer+2272,std::uint64_t(0x11e4e8));
  put(outer+2288,std::uint64_t(owner));put(outer+2304,std::uint64_t(0x11e430));
  put(outer+2320,std::uint64_t(owner));put(outer+2336,std::uint64_t(0x2bfb88));
  const unsigned slot=0xadeae0+unsigned(ld16(sprite))*320;
  put(slot,std::int32_t(64));put(slot+16,std::uint16_t(0));
  put(slot+26,std::uint16_t(64));put(slot+32,0x20058dc5e2410200ull);
  put(ctx,base);put(ctx+4,base);put(ctx+48,0u);put(ctx+64,bank);put(ctx+100,0);
  Cpu c{};c.budget=tight?64:100000;c.r[28].d[0]=at1_texture_label_binding.global_pointer;
  c.r[29].d[0]=outer-32;c.r[31].d[0]=0x114a70;c.r[21].d[0]=widget;c.r[23].d[0]=ctx;
  c.r[22].d[0]=1728*16;c.r[30].d[0]=1824*16;c.r[4].d[0]=ctx;c.r[5].d[0]=sprite;
  c.r[6].d[0]=(1728+130-84/2)*16;c.r[7].d[0]=(1824+19)*16;
  std::memcpy(before.data(),g_ram,kRamSize);std::memcpy(before_spr.data(),g_spr,kScratchpadSize);
  auto original=c;caption_aot::run_original(original);
  check((original.budget < -8)==tight && ld32(ctx+48)==5 && ld32(ctx)==base+80);
  std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(expected_spr.data(),g_spr,kScratchpadSize);
  std::memcpy(g_ram,before.data(),kRamSize);std::memcpy(g_spr,before_spr.data(),kScratchpadSize);
  scratch_revision::invalidate();at1::native_packets::reset();
  auto native=c;caption_aot::run_native(native);
  check(!std::memcmp(&original,&native,sizeof c));check(!std::memcmp(expected.data(),g_ram,kRamSize));
  check(!std::memcmp(expected_spr.data(),g_spr,kScratchpadSize) && submits==0);
  const auto prev=gif::native_deliveries;
  native.r[4].d[0]=ctx;native.r[31].d[0]=0x123456;
  caption_aot::unit_0001(native,259,0);
  check(gif::last_bytes.size()==80 && !std::memcmp(gif::last_bytes.data(),expected_spr.data()+bank*8192,80));
  if (gif::native_deliveries!=prev+1)
   throw std::runtime_error(tight?"complete System heading lost at budget deadline":"System heading fixture not admitted");
  check(gif::last_message.claim_count==1 && gif::last_message.claims[0].offset==0);
  check(ld32(ctx)==kScratchpadBase+(bank^1)*8192 && ld32(ctx+48)==0);
  at1::native_ui::Canvas canvas;
  check(at1::native_packets::take(gif::last_message.claims[0].token,gif::last_bytes,canvas));
  check(canvas.width==154 && canvas.height==32 && canvas.x==53 && canvas.y==19);
  check(std::any_of(canvas.rgba.begin(),canvas.rgba.end(),[](auto p){return p>>24;}));
  ++accepted;++claims;
 }
 if(argc==4){std::ofstream out(argv[3],std::ios::binary);auto word=[&](unsigned v){out.write(reinterpret_cast<const char*>(&v),4);};word(unsigned(captures.size()));for(const auto&v:captures){word(v.x);word(v.y);word(v.width);word(v.height);word(v.raster_scale);for(auto p:v.rgba)word(p);}check(bool(out));}
 std::cout<<"PASS "<<checks<<" checks "<<cases<<" cases "<<accepted<<" native DMA sidecars / "<<claims<<" claims; actual retail producer/flush and actual deliver; guest bytes unchanged\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
