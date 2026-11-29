#include "at1_native_packets.hpp"
#include "at1_caption_transport.hpp"
#include "at1_scene_capture.hpp"
#include "at1_q38_source.hpp"
#include "at1_scene_fade.hpp"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#include "at1_hse_dma_hooks.hpp"
#pragma GCC diagnostic pop
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include "gs/gif.hpp"
#include <deque>
#include <iostream>
#include <stdexcept>
#include <tuple>
#include <source_location>
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;
namespace gif {
bool try_tim2_upload(unsigned,const std::uint8_t*,unsigned) { return false; }
void render(int,const std::uint8_t*,std::uint32_t);void transfer(int,const std::uint8_t*,std::uint32_t);
void render_native(const at1::native_packets::Message&);void transfer_native(const at1::native_packets::Message&);
void render_scene(const at1_scene_provenance::Message&);void transfer_scene(const at1_scene_provenance::Message&);
void render_reset();bool native_packet_render_ready(bool);bool native_ui_render_ready();
void end_runaway_kick(unsigned){throw std::runtime_error("unexpected runaway");}
}
namespace gs {
struct State {float q=0;std::uint64_t prim=0,prmode=0,prmodecont=0,fog=0;int count=0; struct Context {std::uint64_t frame{},test{},alpha{},zbuf{};} ctx[2];}g_state;
unsigned native_draws=0,image_qwords=0;bool reject_gpu=false,trace=false;
std::vector<std::pair<unsigned,std::uint64_t>> writes;
std::vector<std::size_t> native_positions;
struct HudWrite {unsigned reg;std::uint64_t value;int before;std::optional<at1::hud_packets::Pair> pair,portrait;};
std::vector<HudWrite> hud_writes;
std::vector<at1::hud_packets::Pair> caption_hud;
void write(unsigned reg,std::uint64_t value){
 // Match production PRIM reset, vertex insertion and kick() count retirement.
 // The boundary observes the scope before consuming the second sprite vertex.
 const auto witness=[](const at1::hud_packets::Pair *p) {
   return p?std::optional<at1::hud_packets::Pair>{*p}:std::nullopt;
 };
 hud_writes.push_back({reg,value,g_state.count,witness(at1::hud_packets::active),witness(at1::hud_packets::active_portrait)});
 writes.emplace_back(reg,reg==15?0:value);
 if(reg==0){g_state.prim=value;g_state.count=0;}
 else if(reg==4 || reg==5 || reg==12 || reg==13){
  if(g_state.count>=3)g_state.count=2;
  ++g_state.count;
  const unsigned prim=unsigned(g_state.prim)&7u;
  const int needed=(prim==0 || prim==7)?1:(prim==1 || prim==2 || prim==6)?2:3;
  if(g_state.count>=needed)g_state.count=prim==2?1:(prim==4 || prim==5)?2:0;
 }
}
void write_packed(unsigned reg,const Reg128&q){write(reg,q.d[0]);}
void write_packed_run(const std::uint8_t *p,unsigned n,std::uint64_t regs,unsigned nreg,unsigned reg){
 for(unsigned i=0;i<n;++i){Reg128 q;std::memcpy(&q,p+i*16,16);write_packed(unsigned(regs>>(reg*4))&15,q);reg=(reg+1)%nreg;}
}
namespace scene_fade {
std::vector<std::size_t> positions;
bool render() {
 if(reject_gpu)return false;
 positions.push_back(writes.size());
 write(1,0);write(5,x0|(std::uint64_t(y0)<<32));write(5,x1|(std::uint64_t(y1)<<32));
 return true;
}
}
void write_image(const std::uint8_t*,unsigned n){image_qwords+=n;}
void signal(unsigned,std::uint64_t){}void note_transfer(unsigned,std::uint64_t){}
namespace queue {
/* ACTUAL_QUEUE_TYPES */
enum class Role {Emulation,Vu,Render};
struct Ring {static constexpr std::uint32_t kSpilled=0x80000000u;};
struct Item {Type type;unsigned arg0,arg1;std::vector<std::uint8_t> bytes;};
std::deque<Item> vu_messages,render_messages;bool on=false,vu_on=false;Role who=Role::Emulation;
bool active(){return on;}bool vu_active(){return vu_on;}Role &role(){return who;}
void post(Type type,unsigned a,unsigned b,const void*data,unsigned bytes){
 const auto*p=static_cast<const std::uint8_t*>(data);Item item{type,a,b,{}};
 if(bytes)item.bytes.assign(p,p+bytes);
 (who==Role::Emulation&&vu_on?vu_messages:render_messages).push_back(std::move(item));
 }
 struct Outbox {
 void post(Type type,unsigned a,unsigned b,const void *data,unsigned bytes) { queue::post(type,a,b,data,bytes); }
 bool try_post(Type type,unsigned a,unsigned b,const void *data,unsigned bytes) { post(type,a,b,data,bytes); return true; }
 bool try_post_split(Type type,unsigned a,unsigned b,const void *data,unsigned bytes,const void *trailer,unsigned n) {
  if (!data || !bytes || !trailer || !n || std::uint64_t(bytes)+n>UINT32_MAX) return false;
  post_with_trailer(type,a,b,data,bytes,trailer,n);
  return true;
 }
 void post_with_trailer(Type type,unsigned a,unsigned b,const void *data,unsigned bytes,const void *trailer,unsigned n,
                         const void *records=nullptr,unsigned count=0) {
  const auto *suffix=static_cast<const std::uint8_t*>(trailer);
  post(type,a,b,data,bytes);
  auto &item=(who==Role::Emulation&&vu_on?vu_messages:render_messages).back();
  item.bytes.insert(item.bytes.end(),suffix,suffix+n);
  if(count) {
   const auto *begin=static_cast<const std::uint8_t*>(records);
   item.bytes.insert(item.bytes.end(),begin,begin+count);
  }
 }
 };
 Outbox outbox(){return {};}
 }
bool native_sprite_ready(){return !trace;}
struct CaptureFlag {unsigned id{};bool image{};};
CaptureFlag g_title_capture,g_new_game_scratch,g_new_game_band,g_new_game_capture,g_fmv_capture;
bool g_new_game_pair_capture{};
namespace gpu {bool draw_native_ui(State&,const at1::native_ui::Canvas&c,const char ** = nullptr){if(reject_gpu||!at1::native_ui::valid(c))return false;if(at1::hud_packets::active)caption_hud.push_back(*at1::hud_packets::active);native_positions.push_back(writes.size());++native_draws;return true;}}
void retire_native_texture(const at1::native_ui::Canvas&c){
 // Production retires with XYZ3 (draw=false), then accounts these as the two
 // omitted XYZ2 writes. Preserve that distinction in the observed HUD scope.
 const auto&t=c.texture_tail;write(0,0x156);write(6,t.tex0);write(1,t.rgbaq);write(3,t.uv0);
 write(13,t.xyz0);writes.back().first=5;write(3,t.uv1);write(13,t.xyz1);writes.back().first=5;write(15,0);
}
// Register/vertex writes are captured at the mock GS boundary; the full
// production sprite retirement is extracted by the Python fixture.
std::uint64_t g_writes[128]{},g_primitives=0;
std::uint32_t g_setup_generation=0;
/* ACTUAL_SPRITE_RETIRE */
std::uint64_t g_native_ui_accepted=0,g_native_packets_rendered=0,g_native_prompts_rendered=0;
/* ACTUAL_CONSUME */
}
namespace gif {
/* ACTUAL_GIF */
}
namespace vif {void transfer(unsigned,const std::uint8_t*,unsigned){throw std::runtime_error("unexpected VIF");}}
namespace dma_fixture {
struct Channel {unsigned sadr=0,chcr=1;}g_ch[10];
const std::uint8_t*source(unsigned a){return(a&0x80000000)?g_spr+(a&16383):g_ram+(a&(kRamSize-16));}
/* ACTUAL_DMA */
}
}
namespace {
unsigned checks=0,cases=0;
void check(bool b,std::source_location at=std::source_location::current()){++checks;
 if(!b)throw std::runtime_error("check "+std::to_string(checks)+" case "+std::to_string(cases)+
                              " at "+at.file_name()+":"+std::to_string(at.line()));}
using Message=at1::native_packets::Message;
std::array<std::uint8_t,80> packet(unsigned seed=0){
 const std::array<std::uint64_t,10> q{0x8400000000008001ull,0xf5353160ull,0x156,0x123400,
  0x3f80000080808080ull,0,std::uint64_t(1728*16)|(std::uint64_t(1824*16)<<16),0x00200020,
  std::uint64_t(1730*16)|(std::uint64_t(1826*16)<<16),seed};
 std::array<std::uint8_t,80> p{};std::memcpy(p.data(),q.data(),80);return p;
}
at1::native_ui::Canvas canvas(const std::array<std::uint8_t,80>&p){
 at1::native_ui::Canvas c;c.width=c.height=2;c.rgba.assign(4,0x80ffffff);c.textured_state=true;
 auto word=[&](unsigned i){return ps2::load<std::uint64_t>(p.data()+8*i);};
 c.texture_tail={word(3),word(4),word(5),word(7),word(6),word(8)};return c;
}
auto scan_state(const ps2::gif::Path &p){
 return std::tuple(p.active,p.nloop,p.loop,p.nreg,p.reg,p.flg,p.regs,p.eop,p.address_data);
}
auto held_state(){
 const auto &h=ps2::gif::g_held;
 return std::tuple(h.masked,h.mid_packet,h.flowing,h.left,h.eop,h.data);
}
void fresh(unsigned mode){
 ++cases;at1::native_packets::reset();ps2::scratch_revision::invalidate();
 ps2::gs::writes.clear();ps2::gs::native_positions.clear();ps2::gs::hud_writes.clear();ps2::gs::caption_hud.clear();ps2::gs::g_state={};ps2::gs::native_draws=0;ps2::gs::image_qwords=0;ps2::gs::reject_gpu=false;ps2::gs::trace=false;
 ps2::gs::g_title_capture={};ps2::gs::g_new_game_scratch={};ps2::gs::g_new_game_band={};
 ps2::gs::g_new_game_capture={};ps2::gs::g_fmv_capture={};ps2::gs::g_new_game_pair_capture=false;
 ps2::gs::queue::on=mode!=0;ps2::gs::queue::vu_on=mode==2;ps2::gs::queue::who=ps2::gs::queue::Role::Emulation;
 ps2::gs::queue::vu_messages.clear();ps2::gs::queue::render_messages.clear();
 for(auto&p:ps2::gif::g_paths)p={};
 for(auto&p:ps2::gif::g_scan)p={};
 ps2::gif::g_held={};std::memset(ps2::gif::g_tags,0,sizeof ps2::gif::g_tags);
}
void stage(unsigned offset,const std::array<std::uint8_t,80>&p){
 ps2::scratch_revision::written(offset,80);std::memcpy(ps2::g_spr+offset,p.data(),80);
 check(at1::native_packets::stage(offset,p,canvas(p)));
}
void drain(bool vu){
 auto&q=vu?ps2::gs::queue::vu_messages:ps2::gs::queue::render_messages;
 ps2::gs::queue::who=vu?ps2::gs::queue::Role::Vu:ps2::gs::queue::Role::Render;
 while(!q.empty()){
 auto item=std::move(q.front());q.pop_front();
 if(item.type==ps2::gs::queue::kGifNative){
  using namespace ps2;
  const struct {unsigned arg1,bytes;} h{item.arg1,unsigned(item.bytes.size())};
  const auto *payload=item.bytes.data();
  if(vu){/* ACTUAL_VU_READER */}else{/* ACTUAL_GS_READER */}
 }
 else if(item.type==ps2::gs::queue::kGifScene){check(item.bytes.size()==sizeof(ps2::at1_scene_provenance::Message));ps2::at1_scene_provenance::Message m;std::memcpy(&m,item.bytes.data(),sizeof m);
 if(vu)ps2::gif::transfer_scene(m);else ps2::gif::render_scene(m);}
 else if(item.type==ps2::gs::queue::kGif){if(vu)ps2::gif::transfer_queued(int(item.arg0),item.bytes.data(),item.arg1,item.bytes.size());else ps2::gif::render_queued(int(item.arg0),item.bytes.data(),item.arg1,item.bytes.size());}
 else {if(vu){ps2::gif::drop_held();ps2::gs::queue::post(item.type,item.arg0,item.arg1,nullptr,0);}else ps2::gif::render_reset();}
 }
}
void flush(){drain(true);drain(false);ps2::gs::queue::who=ps2::gs::queue::Role::Emulation;}
std::vector<std::pair<unsigned,std::uint64_t>> expected(const std::array<std::uint8_t,80>&p){
 std::vector<std::pair<unsigned,std::uint64_t>> r;const auto regs=ps2::load<std::uint64_t>(p.data()+8);
 for(unsigned i=0;i<8;++i){unsigned reg=(regs>>(i*4))&15;r.emplace_back(reg,reg==15?0:ps2::load<std::uint64_t>(p.data()+(i+2)*8));}return r;
}
}
#ifndef AT1_PACKET_TRANSPORT_HELPERS_ONLY
static void retired_geometry_state() {
 using namespace ps2;
 using namespace ps2::gif;
 constexpr std::uint64_t old_geometry_regs=0x41543147454f4d0full;
 g_paths[3]={true,5,2,1,0,0,old_geometry_regs,true,false};
 state::Writer original;original.set_version(13);
 gif::state(original);
 for(unsigned version:{14u,15u}) {
  state::Reader initial(original.out.data(),original.out.size());initial.set_version(13);
  gif::state(initial);
  state::Writer current;current.set_version(version);
  gif::state(current);
  const auto prefix=original.out.size();
  check(current.out.size()==prefix+8*sizeof(std::uint32_t));
  check(std::equal(original.out.begin(),original.out.end(),current.out.begin()));
  check(std::all_of(current.out.begin()+prefix,current.out.end(),[](auto n){return n==0;}));
  store<std::uint32_t>(current.out.data()+prefix+24,5);
  store<std::uint32_t>(current.out.data()+prefix+28,2);
  current.out.resize(current.out.size()+32,0x7f); // already received payload
  current.tag("following");
  state::Reader loaded(current.out.data(),current.out.size());loaded.set_version(version);
  gif::state(loaded);
  loaded.tag("following");
  check(g_paths[3].active && g_paths[3].loop==2);
  // Finish the old NOP and then process the next original PACKED tag.
  const std::array<std::uint64_t,10> path_tail{0,0,0,0,0,0,0x1000000000008001ull,10,0x80,0};
  gs::writes.clear();
  render(3,reinterpret_cast<const std::uint8_t *>(path_tail.data()),5);
  check(!g_paths[3].active);
  check(gs::writes==std::vector<std::pair<unsigned,std::uint64_t>>{{15,0},{15,0},{15,0},{10,0x80}});
 }
 render_reset();
 gs::writes.clear();
 gs::hud_writes.clear();
}
static void ordered_frame_fade() {
 using namespace ps2;
 namespace f=gs::scene_fade; namespace q=gs::queue;
 const std::array<std::uint64_t,8> fade{f::tag,f::regs,0,128ull<<32,
     f::x0|(std::uint64_t(f::y0)<<32),0,f::x1|(std::uint64_t(f::y1)<<32),0};
 const std::array<std::uint64_t,4> path1{0x1000000000008001ull,10,71,0};
 using Writes=std::vector<std::pair<unsigned,std::uint64_t>>;
 const auto playback=[&](bool claim,bool aba,bool refuse) {
  fresh(2);
  f::positions.clear();
  q::who=q::Role::Vu;gif::set_path3_masked(true);q::who=q::Role::Emulation;
  std::memcpy(g_spr,fade.data(),f::bytes);
  std::memcpy(g_spr+f::bytes,fade.data(),f::bytes);
  scratch_revision::written(0,2*f::bytes);
  if(claim) f::authored(kScratchpadBase+f::bytes,{g_spr+f::bytes,f::bytes});
  if(aba) scratch_revision::written(f::bytes,1);
  dma_fixture::deliver(2,0x80000000u,2*f::qwords);
  check(q::vu_messages.size()==1 && q::render_messages.empty());
  check(gif::stream_bytes(3,2*f::qwords,q::vu_messages.front().bytes.size())==2*f::bytes);
  drain(true);
  check(q::render_messages.empty() && gif::g_held.data.size()==2*f::bytes);
  gif::set_path3_masked(false); // first, identical but unowned packet
  check(q::render_messages.size()==1 && gif::g_held.data.size()==f::bytes);
  gif::set_path3_masked(true);
  gif::transfer(1,reinterpret_cast<const std::uint8_t *>(path1.data()),2);
  gif::set_path3_masked(false);
  gs::reject_gpu=refuse;
  drain(false);
  check(f::positions==(claim&&!aba&&!refuse ? std::vector<std::size_t>{6} : std::vector<std::size_t>{}));
  check(gif::g_tags[3][0]==2 && !gif::g_paths[3].active && gif::g_paths[3].loop==1);
  check(gs::writes.size()==9 && gs::writes[4]==std::pair<unsigned,std::uint64_t>{10,71});
  return Writes(gs::writes);
 };
 const auto stock=playback(false,false,false);
 check(playback(true,false,false)==stock);
 check(playback(true,true,false)==stock);
 check(playback(true,false,true)==stock);
 std::cout<<"Ordered frame fade: duplicate tag, masked VU, interposed PATH1, ABA and late refusal preserve PATH3 writes.\n";
}

int main(){try{
 ordered_frame_fade();
 retired_geometry_state();
 at1::native_ui::packet_consumer::consume.store(ps2::gs::consume_native_packet);
 at1::native_ui::packet_consumer::invalidate_claims.store(at1::native_packets::reset);
 for(unsigned mode=0;mode<3;++mode)for(unsigned offset:{0u,8192u})for(unsigned seed=0;seed<16;++seed){
  fresh(mode);auto p=packet(seed);stage(offset,p);ps2::dma_fixture::deliver(2,0x80000000|offset,5);
  const auto native_held_before_pump=held_state();
  const auto native_scan_before_pump=scan_state(ps2::gif::g_scan[3]);
  if(mode==2){
   const auto &scan=ps2::gif::g_scan[3];
   check(!scan.active && scan.loop==1 && scan.nloop==1 && scan.nreg==8 &&
         scan.reg==0 && scan.flg==1 && scan.regs==0xf5353160ull);
   check(ps2::gs::queue::vu_messages.size()==1 && ps2::gs::queue::render_messages.empty());
  }
  if(mode){
   const auto &q=mode==2?ps2::gs::queue::vu_messages:ps2::gs::queue::render_messages;
   check(q.size()==1 && q.front().type==ps2::gs::queue::kGifNative && q.front().bytes.size()==112);
   check(std::equal(p.begin(),p.end(),q.front().bytes.begin()));
  }
  // Rewrite source BEFORE queued consumers: they must use their owned original.
  ps2::scratch_revision::written(offset,80);std::memset(ps2::g_spr+offset,0xff,80);
  if(mode==2){const auto original=ps2::gs::queue::vu_messages.front().bytes;drain(true);
   check(ps2::gs::queue::render_messages.size()==1 && ps2::gs::queue::render_messages.front().bytes==original);}
  flush();
  const auto native_held_after_pump=held_state();
  const auto native_scan_after_pump=scan_state(ps2::gif::g_scan[3]);
  check(ps2::gs::native_draws==1);check(ps2::gs::writes==expected(p));check(!ps2::gif::g_paths[3].active);check(ps2::gif::g_tags[3][1]==1);
  // The original transfer/out owners scan on EE before posting to VU. Match
  // every scanner field both before and after the consumer queues are pumped.
  fresh(mode);ps2::gif::transfer(3,p.data(),5);
  check(held_state()==native_held_before_pump);
  check(scan_state(ps2::gif::g_scan[3])==native_scan_before_pump);
  flush();check(held_state()==native_held_after_pump);check(scan_state(ps2::gif::g_scan[3])==native_scan_after_pump);
  check(ps2::gs::native_draws==0);check(ps2::gs::writes==expected(p));
 }
 // One selected identical packet INSIDE a batch. Earlier/later identical
 // tags cannot steal its token; the original queue message remains indivisible.
 for(unsigned mode=0;mode<3;++mode)for(unsigned bank:{0u,8192u})for(unsigned qwc:{15u,512u})for(unsigned why=0;why<5;++why){
  fresh(mode);auto p=packet(42);std::array<std::uint8_t,8192> bytes{};
  for(unsigned i=0;i<3;++i)std::copy(p.begin(),p.end(),bytes.begin()+i*80);
  std::memcpy(ps2::g_spr+bank,bytes.data(),qwc*16);stage(bank+80,p);
  if(why==1)ps2::scratch_revision::written(bank+81,1); // ABA
  if(why==2)ps2::gs::reject_gpu=true;
  if(why==3)ps2::gif::g_held.masked=true;
  if(why==4)at1::native_packets::discard_pending();
  ps2::dma_fixture::deliver(2,0x80000000|bank,qwc);
  const auto scanned=scan_state(ps2::gif::g_scan[3]);
  if(mode==2)check(ps2::gs::queue::vu_messages.size()==1);
  ps2::scratch_revision::written(bank,qwc*16);std::memset(ps2::g_spr+bank,0xff,qwc*16);
  drain(true);if(why==3){check(ps2::gif::g_held.data==std::vector<std::uint8_t>(bytes.begin(),bytes.begin()+qwc*16));ps2::gif::g_held.masked=false;ps2::gif::release(false);}flush();
  check(ps2::gs::native_draws==(why==0?1u:0u));
  if(why==0)check(ps2::gs::native_positions==std::vector<std::size_t>{8});
  const auto actual=ps2::gs::writes;const auto final_path=scan_state(ps2::gif::g_paths[3]);
  const auto final_scan=scan_state(ps2::gif::g_scan[3]);
  fresh(mode);if(why==3)ps2::gif::g_held.masked=true;
  ps2::gif::transfer(3,bytes.data(),qwc);check(scan_state(ps2::gif::g_scan[3])==scanned);
  drain(true);if(why==3){ps2::gif::g_held.masked=false;ps2::gif::release(false);}flush();
  check(ps2::gs::writes==actual);check(scan_state(ps2::gif::g_paths[3])==final_path);check(scan_state(ps2::gif::g_scan[3])==final_scan);
 }
 // A DMA suffix may end inside PACKED, REGLIST or IMAGE. Compare every
 // Held field before/after queue pumps, then mask PATH3 during continuation:
 // finish the in-flight tag, hold the following caption, and release later.
 for(unsigned mode=0;mode<3;++mode)for(unsigned flg=0;flg<3;++flg){
  const auto p=packet(75);std::array<std::uint8_t,112> bytes{};
  std::copy(p.begin(),p.end(),bytes.begin());
  ps2::store<std::uint64_t>(bytes.data()+80,3ull|0x8000ull|(std::uint64_t(flg)<<58)|(1ull<<60));
  ps2::store<std::uint64_t>(bytes.data()+88,flg==0?14ull:3ull);
  const unsigned remaining=flg==1?1:2;
  std::vector<std::uint8_t> continuation(remaining*16+80);
  std::copy(p.begin(),p.end(),continuation.begin()+remaining*16);
  auto run=[&](bool native){
   fresh(mode);std::vector<decltype(held_state())> history;
   if(native){std::memcpy(ps2::g_spr,bytes.data(),bytes.size());stage(0,p);ps2::dma_fixture::deliver(2,0x80000000,7);}
   else ps2::gif::transfer(3,bytes.data(),7);
   history.push_back(held_state());flush();history.push_back(held_state());
   check(ps2::gif::g_held.mid_packet && ps2::gif::g_held.left==remaining && ps2::gif::g_held.eop);
   ps2::gif::g_held.masked=true;
   ps2::gif::transfer(3,continuation.data(),unsigned(continuation.size()/16));
   history.push_back(held_state());flush();history.push_back(held_state());
   check(!ps2::gif::g_held.mid_packet && !ps2::gif::g_held.left);
   check(ps2::gif::g_held.data==std::vector<std::uint8_t>(p.begin(),p.end()));
   // release belongs to the VU owner when VU transport is enabled.
   ps2::gs::queue::who=mode==2?ps2::gs::queue::Role::Vu:ps2::gs::queue::Role::Emulation;
   ps2::gif::g_held.masked=false;ps2::gif::release(false);flush();history.push_back(held_state());
   check(ps2::gs::native_draws==(native?1u:0u));
   return std::tuple(history,ps2::gs::writes,ps2::gs::image_qwords,scan_state(ps2::gif::g_paths[3]),scan_state(ps2::gif::g_scan[3]));
  };
  const auto original=run(false);check(run(true)==original);
 }
 // Invalid caption metadata cannot discard a bounded original batch, through
 // either public transfer or direct render. It must also consume its token.
 for(unsigned mode=0;mode<3;++mode)for(unsigned badkind=0;badkind<3;++badkind)for(bool direct:{false,true}){
  fresh(mode);const auto p=packet(123);stage(0,p);Message message;check(at1::native_packets::seal(0,p,message));
  message.claims[0].offset=badkind==0?1:badkind==1?80:0xffffffffu;
  check(!at1::native_packets::valid_message(message));
  if(direct)ps2::gif::render_native(message);else ps2::gif::transfer_native(message);
  flush();check(ps2::gs::writes==expected(p));check(ps2::gs::native_draws==0);
  at1::native_ui::Canvas c;check(!at1::native_packets::take(message.claims[0].token,p,c));
 }
 // Both exact queue readers must preserve a bounded GIF stream even with a
 // malformed trailer and refuse a stream that cannot supply its original bytes.
 for(unsigned mode:{1u,2u})for(unsigned why=0;why<5;++why){
  fresh(mode);const auto p=packet(19);stage(0,p);ps2::dma_fixture::deliver(2,0x80000000,5);
  auto &q=mode==2?ps2::gs::queue::vu_messages:ps2::gs::queue::render_messages;
  auto &wire=q.front().bytes;
  const auto original=wire;
  if(why==0)wire.resize(p.size()-1);
  if(why==1)wire.resize(p.size()+1);
  if(why==2)wire.push_back(0);
  if(why==3)wire[p.size()]=0xff; // impossible count
  if(why==4)wire[p.size()+sizeof(at1::native_packets::WireClaims)+8]=1; // bad caption offset, valid framing
  flush();check(ps2::gs::native_draws==0);
  check(ps2::gs::writes==(why==0?decltype(expected(p)){}:expected(p)));
  if(why==4){ps2::gif::render_native_queued(original.data(),5,original.size());check(ps2::gs::native_draws==0);}
 }
 // Multi-claim batch: every caption may retire, in original order. Reverse
 // staging cannot reorder GIF execution, and one stale claim cannot kill peers.
 for(unsigned mode=0;mode<3;++mode)for(unsigned count:{3u,26u,64u})for(unsigned why=0;why<3;++why){
  fresh(mode);auto p=packet(101);std::array<std::uint8_t,8192> bytes{};
  const unsigned qwc=(count+2)*5;
  for(unsigned i=0;i<count+2;++i)std::copy(p.begin(),p.end(),bytes.begin()+i*80);
  std::memcpy(ps2::g_spr,bytes.data(),qwc*16);
  for(unsigned i=count;i>0;--i)stage(i*80,p);
  const unsigned stale=count/2+1;
  if(why==1)ps2::scratch_revision::written(stale*80,1);
  if(why==2)ps2::gs::reject_gpu=true;
  ps2::dma_fixture::deliver(2,0x80000000,qwc);
  if(mode==2)check(ps2::gs::queue::vu_messages.size()==1);
  std::memset(ps2::g_spr,0,qwc*16);flush();
  check(ps2::gs::native_draws==(why==2?0:count-(why==1)));
  std::vector<std::size_t> positions;
  if(why!=2)for(unsigned i=1;i<=count;++i)if(why!=1||i!=stale)positions.push_back(i*8);
  check(ps2::gs::native_positions==positions);
  const auto actual=ps2::gs::writes;fresh(mode);ps2::gif::transfer(3,bytes.data(),qwc);flush();check(ps2::gs::writes==actual);
 }
 // Masked PATH3 downgrades metadata, keeps original bytes in the existing Held.
 for(unsigned mode:{0u,1u,2u}){fresh(mode);auto p=packet(99);stage(0,p);ps2::gif::g_held.masked=true;
  ps2::dma_fixture::deliver(2,0x80000000,5);drain(true);check(ps2::gif::g_held.data==std::vector<std::uint8_t>(p.begin(),p.end()));
  check(ps2::gs::native_draws==0);check(ps2::gs::writes.empty());ps2::gif::g_held.masked=false;ps2::gif::release(false);flush();check(ps2::gs::writes==expected(p));check(ps2::gs::native_draws==0);
 }
 // Actual callback refusal and active predecessor paths never lose the packet.
 for(unsigned mode=0;mode<3;++mode)for(unsigned why=0;why<4;++why){fresh(mode);auto p=packet();stage(0,p);
  if(why==0)ps2::gs::reject_gpu=true;
 if(why==1)ps2::gs::trace=true;
 if(why==2)ps2::gif::g_paths[1].active=true;
  ps2::dma_fixture::deliver(2,0x80000000,5);
 if(why==3){if(mode==0)continue;at1::native_packets::reset();}flush();
  check(ps2::gs::native_draws==0);check(ps2::gs::writes==expected(p));
 }
 // Held-flowing stream must downgrade before entering the ordinary owner.
 for(unsigned mode=0;mode<3;++mode){fresh(mode);auto p=packet(12);stage(0,p);ps2::gif::g_held.flowing=true;
  ps2::dma_fixture::deliver(2,0x80000000,5);flush();check(ps2::gs::native_draws==0);check(ps2::gs::writes==expected(p));check(!ps2::gif::g_held.flowing);
 }
 // An incomplete PATH3 predecessor consumes these bytes as original IMAGE
 // data, never as a new native tag; its metadata must still be dropped once.
 for(unsigned mode=0;mode<3;++mode){fresh(mode);auto p=packet();stage(0,p);
  auto &path=ps2::gif::g_paths[3];path.active=true;path.flg=2;path.nloop=5;
  ps2::dma_fixture::deliver(2,0x80000000,5);flush();check(ps2::gs::native_draws==0);check(ps2::gs::image_qwords==5);check(ps2::gs::writes.empty());
  ps2::dma_fixture::deliver(2,0x80000000,5);flush();check(ps2::gs::native_draws==0);check(ps2::gs::writes==expected(p));
 }
 // Actual DMA unsupported batch is terminal even if byte-identical data is
 // subsequently sent as one supported packet without another producer stage.
 for(unsigned mode=0;mode<3;++mode){fresh(mode);auto p=packet();stage(0,p);std::memset(ps2::g_spr+80,0,8192-64);
  ps2::dma_fixture::deliver(2,0x80000000,513);flush();check(ps2::gs::native_draws==0);
  ps2::dma_fixture::deliver(2,0x80000000,5);flush();check(ps2::gs::native_draws==0);check(ps2::gs::writes.size()==16);
 }
 // Reset before consumption, token replay, corrupted identity and bounded slots.
 for(unsigned mode:{1u,2u}){fresh(mode);auto p=packet();stage(0,p);ps2::dma_fixture::deliver(2,0x80000000,5);ps2::gif::reset();flush();check(ps2::gs::native_draws==0);}
 // Different prompt lengths, every queue mode and both original banks.
 // Queue one earlier draw, then caption -> prompt -> caption in one DMA.
 for(unsigned mode=0;mode<3;++mode)for(unsigned bank:{0u,8192u})for(unsigned spans:{1u,2u,36u,255u})
 for(unsigned refusal=0;refusal<5;++refusal){
  fresh(mode);
  const auto p=packet(41), next=packet(42);
  const auto xy=[](unsigned x,unsigned y){return std::uint64_t(1728*16+x*16)|
      (std::uint64_t(1824*16+y*16)<<16)|(37ull<<32);};
  std::vector<std::uint64_t> run{spans|(1ull<<15)|(1ull<<58)|(4ull<<60),0x5510};
  for(unsigned i=0;i<spans;++i)run.insert(run.end(),{0x146,0x40ffffff,xy(i,0),xy(i+1,1)});
  const auto size=unsigned(run.size()*8);
  const auto prompt=std::span(reinterpret_cast<const std::uint8_t*>(run.data()),size);
  auto c=at1::native_ui::Canvas{0,0,spans,1,std::vector<std::uint32_t>(spans,0x40ffffff)};
  c.sprite_state=true;
  c.sprite_tail={(spans-1)*16,0,spans*16,16,37,spans,64};
  const bool fitting=2*p.size()+size<=8192;
  // The largest case crosses the scratch-bank boundary only when both
  // neighbours are present. Send it on its own to exercise the long claim.
  const unsigned start=fitting?unsigned(p.size()):0;
  if(fitting){
   std::memcpy(ps2::g_spr+bank,p.data(),p.size());
   std::memcpy(ps2::g_spr+bank+p.size()+size,next.data(),next.size());
  }
  std::memcpy(ps2::g_spr+bank+start,prompt.data(),size);
  ps2::scratch_revision::written(bank+start,size);
  check(at1::native_packets::stage(bank+start,prompt,c));
  if(refusal==1)ps2::scratch_revision::written(bank+start+size-1,1); // identical rewrite, last lane
  if(refusal==2)ps2::gs::reject_gpu=true;
  if(refusal==3)ps2::gs::trace=true;
  // An already open other path forbids native admission even at a valid tag.
  if(refusal==4)ps2::gif::g_paths[1].active=true;
  ps2::gif::transfer(3,p.data(),5);
  ps2::dma_fixture::deliver(2,0x80000000u|bank,(size+(fitting?160:0))/16);
  flush();
  check(ps2::gs::native_draws==(refusal==0?1u:0u));
  if(refusal==0)check(ps2::gs::native_positions==std::vector<std::size_t>{fitting?16u:8u});
  check(!ps2::gif::g_paths[3].active && ps2::gif::g_paths[3].loop==(fitting?1u:spans));
  check(ps2::gif::g_tags[3][1]==(fitting?4u:2u));
  const auto &writes=ps2::gs::writes;
  check(writes.size()==8+(fitting?16:0)+4*(refusal==0?1:spans));
  const auto at=fitting?16:8;
  check(writes[at]==std::make_pair(0u,std::uint64_t(0x146)) && writes[at+1]==std::make_pair(1u,std::uint64_t(0x40ffffff)));
  check(writes[at+3].first==(refusal==0?13u:5u));
  if(fitting) {
   const auto want=expected(next);
   check(std::equal(want.begin(),want.end(),writes.end()-8));
  }
 }

 fresh(0);auto p=packet();std::vector<Message> messages;
 for(unsigned i=0;i<64;++i){stage(0,p);Message m;check(at1::native_packets::seal(0,p,m));messages.push_back(m);}
 stage(0,p);Message extra;check(!at1::native_packets::seal(0,p,extra));
 ps2::gif::render_native(messages[0]);check(ps2::gs::native_draws==1);ps2::gif::render_native(messages[0]);check(ps2::gs::native_draws==1);
 auto bad=messages[1];bad.packet[24]^=1;ps2::gif::render_native(bad);ps2::gif::render_native(messages[1]);check(ps2::gs::native_draws==1);
 at1::native_packets::reset();ps2::gif::render_native(messages[2]);check(ps2::gs::native_draws==1);
 // Generation ABA and explicit yield/discard invalidate native claims.
 for(unsigned why=0;why<2;++why){fresh(0);stage(0,p);
 if(why==0)ps2::scratch_revision::written(0,1);
 if(why==1)at1::native_packets::discard_pending();
  ps2::dma_fixture::deliver(2,0x80000000,5);check(ps2::gs::native_draws==0);check(ps2::gs::writes==expected(p));}
 // Exercise the new battle observer through the real delivery, masking and
 // GIF parser owners above. The staged witness is controlled input: this does
 // not authenticate a retail producer or make the GS recording sink a GPU.
 namespace capture=ps2::at1_scene_capture;
 enum class HseCase {ordinary,masked,predecessor,aba,reset,interleaved};
 struct HseRun {unsigned mode,bank;HseCase kind;};
 const HseRun hse_runs[]={{0,0,HseCase::ordinary},{1,8192,HseCase::ordinary},
     {2,0,HseCase::ordinary},{2,8192,HseCase::masked},{1,0,HseCase::predecessor},
     {1,8192,HseCase::aba},{2,0,HseCase::reset},{0,8192,HseCase::interleaved}};
 for(const auto &test:hse_runs){
  std::array<std::uint8_t,176> hse{};
  ps2::store<std::uint64_t>(hse.data(),0xa0aa400000008001ull);
  ps2::store<std::uint64_t>(hse.data()+8,0xffffff5353535316ull);
  for(unsigned i=1;i<11;++i){
   ps2::store<std::uint64_t>(hse.data()+16*i,0x1000ull+i);
   ps2::store<std::uint64_t>(hse.data()+16*i+8,0x2000ull+i);
  }
  // Equal neighbors cannot identify which source packet acquired the receipt.
  std::vector<std::uint8_t> bytes(hse.begin(),hse.end());
  bytes.insert(bytes.end(),hse.begin(),hse.end());
  const unsigned relative=test.kind==HseCase::predecessor?0:176;
  const auto run=[&](bool observed){
   fresh(test.mode);
   capture::configure(observed,+[]{return std::uint64_t(77);});
   ps2::scratch_revision::written(test.bank,unsigned(bytes.size()));
   std::memcpy(ps2::g_spr+test.bank,bytes.data(),bytes.size());
   if(test.kind==HseCase::predecessor){
    const std::array<std::uint64_t,2> image{11ull|0x8000ull|(2ull<<58),0};
    ps2::gif::transfer(3,reinterpret_cast<const std::uint8_t*>(image.data()),1);flush();
    check(ps2::gif::g_held.mid_packet&&ps2::gif::g_paths[3].active);
   }
   capture::BattleHsePacket witness{};
   witness.source_frame=77;witness.scratch_offset=test.bank+relative;witness.packet=hse;
   witness.completed_writes={ps2::scratch_revision::snapshot80(witness.scratch_offset),
       ps2::scratch_revision::snapshot80(witness.scratch_offset+80),
       ps2::scratch_revision::snapshot80(witness.scratch_offset+96)};
   if(observed)capture::battle_hse.remember(witness);
   if(test.kind==HseCase::aba){
    ps2::scratch_revision::written(witness.scratch_offset+56,1);
    ps2::g_spr[witness.scratch_offset+56]^=1;
    ps2::scratch_revision::written(witness.scratch_offset+56,1);
    ps2::g_spr[witness.scratch_offset+56]^=1;
   }
   if(test.kind==HseCase::reset)capture::retire_battle_hse();
   if(test.kind==HseCase::masked)ps2::gif::g_held.masked=true;
   ps2::dma_fixture::g_ch[2].chcr=test.kind==HseCase::interleaved?9:1;
   ps2::dma_fixture::deliver(2,0x80000000u|test.bank,22);
   const auto scan_before=scan_state(ps2::gif::g_scan[3]);
   const auto held_before=held_state();
   if(test.mode){
    const auto &queue=test.mode==2?ps2::gs::queue::vu_messages:ps2::gs::queue::render_messages;
    check(queue.size()==1);
    check(queue.front().type==ps2::gs::queue::kGif&&queue.front().arg0==3&&queue.front().arg1==22);
    const auto &msg=queue.front();
    check(ps2::gif::stream_bytes(3,22,msg.bytes.size())==bytes.size());
    check(std::equal(bytes.begin(),bytes.end(),msg.bytes.begin()));
   }
   // The EE may reuse the whole bank before either consumer runs. The actual
   // queued or held payload must remain the one witnessed at DMA submission.
   ps2::scratch_revision::written(test.bank,unsigned(bytes.size()));
   std::memset(ps2::g_spr+test.bank,0xff,bytes.size());
   flush();
   if(test.kind==HseCase::masked){
    check(ps2::gs::writes.empty()&&ps2::gif::g_held.data==bytes);
    ps2::gs::queue::who=ps2::gs::queue::Role::Vu;
    ps2::gif::g_held.masked=false;ps2::gif::release(false);flush();
   }
   const unsigned regs[]={6,1,3,5,3,5,3,5,3,5};
   std::vector<std::pair<unsigned,std::uint64_t>> expected_writes;
   for(unsigned part=0;part<(test.kind==HseCase::predecessor?1u:2u);++part){
    expected_writes.emplace_back(0,0x154);
    for(unsigned i=0;i<10;++i)expected_writes.emplace_back(regs[i],0x1001ull+i);
   }
   check(ps2::gs::writes==expected_writes);
   check(ps2::gs::image_qwords==(test.kind==HseCase::predecessor?11u:0u));
   check(ps2::gs::native_draws==0&&!ps2::gif::g_paths[3].active);
   // Even a byte-identical DMA match can be swallowed by an IMAGE predecessor.
   // The report must keep the DMA/GIF/GPU boundaries separate in that case.
   auto *report=std::tmpfile();check(report!=nullptr);
   capture::battle_hse.report(report);check(!std::ferror(report));std::rewind(report);
   std::string text;std::array<char,2048> buffer{};
   while(const auto n=std::fread(buffer.data(),1,buffer.size(),report))text.append(buffer.data(),n);
   check(!std::ferror(report));check(std::fclose(report)==0);
   const bool joined=observed&&test.kind!=HseCase::aba&&test.kind!=HseCase::reset&&test.kind!=HseCase::interleaved;
   check(text.find(joined?"\"dma_joined\":1":"\"dma_joined\":0")!=std::string::npos);
   check(text.find("\"gif_identity_proven\":false,\"gpu_identity_proven\":false")!=std::string::npos);
   if(joined){
    const auto identity="\"dma\":{\"sequence\":1,\"address\":"+std::to_string(0x80000000u|test.bank)+
        ",\"qwc\":22,\"offset\":"+std::to_string(relative)+"}";
    check(text.find(identity)!=std::string::npos);
   }
   capture::configure(false);ps2::dma_fixture::g_ch[2].chcr=1;
   return std::tuple(ps2::gs::writes,ps2::gs::image_qwords,scan_before,held_before,
       scan_state(ps2::gif::g_scan[3]),scan_state(ps2::gif::g_paths[3]),held_state());
  };
  const auto original=run(false);check(run(true)==original);
 }
 std::cout<<"PASS "<<checks<<" checks / "<<cases<<" cases; actual DMA/GIF/callback bodies, owned EE-VU-render transport including battle HSE, no gameplay/GPU claim\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
#endif
