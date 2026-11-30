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
#include <variant>
#include <source_location>
namespace ps2 {
#ifndef AT1_PACKET_TRANSPORT_SHARED_MEMORY
alignas(64) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*){std::abort();}
std::uint16_t slow_ld16(std::uint32_t){std::abort();}
std::uint32_t slow_ld32(std::uint32_t){std::abort();}
std::uint64_t slow_ld64(std::uint32_t){std::abort();}
void slow_st16(std::uint32_t,std::uint16_t){std::abort();}
void slow_st32(std::uint32_t,std::uint32_t){std::abort();}
#endif
namespace gif {
void render(int,const std::uint8_t*,std::uint32_t);void transfer(int,const std::uint8_t*,std::uint32_t);
void render_native(const at1::native_packets::Message&);void transfer_native(const at1::native_packets::Message&);
void render_scene(const at1_scene_provenance::Message&);void transfer_scene(const at1_scene_provenance::Message&);
void render_reset();bool native_packet_render_ready(bool);bool native_ui_render_ready();
}
namespace gs {
struct State {float q=0;std::uint64_t prim=0,prmode=0,prmodecont=0,fog=0,rgbaq=0,uv=0;int count=0; struct Context {std::uint64_t frame{},test{},alpha{},zbuf{};} ctx[2];}g_state;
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
void write_packed(unsigned reg,const Reg128&q){write(reg==0xe?(q.d[1]&255u):reg,q.d[0]);}
const char *g_gsseq=nullptr;
bool consume_hse_sprite(const ::at1::hse_sprite::Sprite &) { return false; }
std::vector<std::size_t> hse_positions;
std::vector<std::tuple<unsigned,unsigned,unsigned,unsigned,std::uint64_t,std::uint64_t>> hse_values;
void vertex(unsigned x,unsigned y,unsigned z,unsigned fog,bool draw) {
 if(!draw)std::abort();
 hse_positions.push_back(writes.size());
 hse_values.emplace_back(x,y,z,fog,g_state.rgbaq,g_state.uv);
 write(4,x|(std::uint64_t(y)<<16)|(std::uint64_t(z)<<32)|(std::uint64_t(fog)<<56));
}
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
std::vector<std::uint8_t> image_bytes;
std::vector<at1_tim2_transfer::SourceIdentity> image_sources;
void write_image(const std::uint8_t *data,unsigned n){image_qwords+=n;image_bytes.insert(image_bytes.end(),data,data+n*16);}
void signal(unsigned,std::uint64_t){}void note_transfer(unsigned,std::uint64_t){}
namespace queue {
/* ACTUAL_QUEUE_TYPES */
enum class Role {Emulation,Ingress,Render};
struct Ring {static constexpr std::uint32_t kSpilled=0x80000000u;};
struct Item {Type type;unsigned arg0,arg1;std::vector<std::uint8_t> bytes;};
std::deque<Item> ingress_messages,render_messages;bool on=false,ingress_on=false;Role who=Role::Emulation;
bool active(){return on;}bool ingress_active(){return ingress_on;}Role &role(){return who;}
void post(Type type,unsigned a,unsigned b,const void*data,unsigned bytes){
 const auto*p=static_cast<const std::uint8_t*>(data);Item item{type,a,b,{}};
 if(bytes)item.bytes.assign(p,p+bytes);
 (who==Role::Emulation&&ingress_on?ingress_messages:render_messages).push_back(std::move(item));
 }
 struct Outbox {
 void post(Type type,unsigned a,unsigned b,const void *data,unsigned bytes) { queue::post(type,a,b,data,bytes); }
 bool try_post(Type type,unsigned a,unsigned b,const void *data,unsigned bytes) { post(type,a,b,data,bytes); return true; }
 bool post_split(Type type,unsigned a,unsigned b,const void *data,unsigned bytes,const void *trailer,unsigned n) {
  if (!data || !bytes || !trailer || !n || std::uint64_t(bytes)+n>UINT32_MAX) return false;
  post_with_trailer(type,a,b,data,bytes,trailer,n);
  return true;
 }
 bool try_post_split(Type type,unsigned a,unsigned b,const void *data,unsigned bytes,const void *trailer,unsigned n) {
  if (!data || !bytes || !trailer || !n || std::uint64_t(bytes)+n>UINT32_MAX) return false;
  post_with_trailer(type,a,b,data,bytes,trailer,n);
  return true;
 }
 void post_with_trailer(Type type,unsigned a,unsigned b,const void *data,unsigned bytes,const void *trailer,unsigned n,
                         const void *records=nullptr,unsigned count=0) {
  const auto *suffix=static_cast<const std::uint8_t*>(trailer);
  post(type,a,b,data,bytes);
  auto &item=(who==Role::Emulation&&ingress_on?ingress_messages:render_messages).back();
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
/* ACTUAL_HSE_RETIRE */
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
 ps2::gs::writes.clear();ps2::gs::native_positions.clear();ps2::gs::hud_writes.clear();ps2::gs::caption_hud.clear();ps2::gs::g_state={};ps2::gs::native_draws=0;ps2::gs::image_qwords=0;ps2::gs::image_bytes.clear();ps2::gs::image_sources.clear();ps2::gs::reject_gpu=false;ps2::gs::trace=false;
 ps2::gs::g_title_capture={};ps2::gs::g_new_game_scratch={};ps2::gs::g_new_game_band={};
 ps2::gs::g_new_game_capture={};ps2::gs::g_fmv_capture={};
 ps2::gs::queue::on=mode!=0;ps2::gs::queue::ingress_on=mode==2;ps2::gs::queue::who=ps2::gs::queue::Role::Emulation;
 ps2::gs::queue::ingress_messages.clear();ps2::gs::queue::render_messages.clear();
 for(auto&p:ps2::gif::g_paths)p={};
 for(auto&p:ps2::gif::g_scan)p={};
 ps2::gif::g_held={};std::memset(ps2::gif::g_tags,0,sizeof ps2::gif::g_tags);
}
void stage(unsigned offset,const std::array<std::uint8_t,80>&p){
 ps2::scratch_revision::written(offset,80);std::memcpy(ps2::g_spr+offset,p.data(),80);
 check(at1::native_packets::stage(offset,p,canvas(p)));
}
void drain(bool ingress){
 auto&q=ingress?ps2::gs::queue::ingress_messages:ps2::gs::queue::render_messages;
 ps2::gs::queue::who=ingress?ps2::gs::queue::Role::Ingress:ps2::gs::queue::Role::Render;
 while(!q.empty()){
 auto item=std::move(q.front());q.pop_front();
 if(item.type==ps2::gs::queue::kGifNative){
  using namespace ps2;
  const struct {unsigned arg0,arg1,bytes;} h{item.arg0,item.arg1,unsigned(item.bytes.size())};
  const auto *payload=item.bytes.data();
  if(ingress){/* ACTUAL_INGRESS_READER */}else{/* ACTUAL_GS_READER */}
 }
 else if(item.type==ps2::gs::queue::kScratchUpload){
  namespace gif=ps2::gif;
  const auto *data=item.bytes.data();
  if(item.arg1==ps2::gs::queue::movie_upload){
   if(ingress)gif::hold_upload({{},unsigned(item.bytes.size()/16),ps2::gs::queue::movie_upload},data);
   else {check(item.bytes.front()==55);ps2::gs::writes.emplace_back(127,55);}
  } else if(item.arg1==ps2::gs::queue::tim2_setup){
   ps2::at1_tim2_transfer::Setup setup{};
   check(item.bytes.size()==sizeof setup);std::memcpy(&setup,data,sizeof setup);check(setup.valid());
   if(ingress)gif::hold_upload({setup,0,{}},nullptr);
   else {
    gif::render_tim2_image_begin(setup.buf,setup.rect,setup.qwc);
    ps2::gs::image_sources.push_back(setup.source);
   }
  }else{
   check(item.arg1==ps2::gs::queue::tim2_pixels && item.bytes.size()%16==0);
   const auto qwc=unsigned(item.bytes.size()/16);
   if(ingress)gif::hold_upload({{},qwc,{}},data);
   else gif::render_tim2_image_data(data,qwc);
  }
 }
 else if(item.type==ps2::gs::queue::kGifScene){check(item.bytes.size()==sizeof(ps2::at1_scene_provenance::Message));ps2::at1_scene_provenance::Message m;std::memcpy(&m,item.bytes.data(),sizeof m);
 if(ingress)ps2::gif::transfer_scene(m);else ps2::gif::render_scene(m);}
 else if(item.type==ps2::gs::queue::kGif){if(ingress)ps2::gif::transfer_queued(int(item.arg0),item.bytes.data(),item.arg1,item.bytes.size());else ps2::gif::render_queued(int(item.arg0),item.bytes.data(),item.arg1,item.bytes.size());}
 else {if(ingress){ps2::gif::drop_held();ps2::gs::queue::post(item.type,item.arg0,item.arg1,nullptr,0);}else ps2::gif::render_reset();}
 }
}
void flush(){drain(true);drain(false);ps2::gs::queue::who=ps2::gs::queue::Role::Emulation;}
std::vector<std::pair<unsigned,std::uint64_t>> expected(const std::array<std::uint8_t,80>&p){
 std::vector<std::pair<unsigned,std::uint64_t>> r;const auto regs=ps2::load<std::uint64_t>(p.data()+8);
 for(unsigned i=0;i<8;++i){unsigned reg=(regs>>(i*4))&15;r.emplace_back(reg,reg==15?0:ps2::load<std::uint64_t>(p.data()+(i+2)*8));}return r;
}
}
#ifndef AT1_PACKET_TRANSPORT_HELPERS_ONLY
static void gif_state_continuation() {
 using namespace ps2;
 using namespace ps2::gif;
 g_paths[3]={true,5,2,1,0,0,15,true,false};
 state::Writer saved;
 gif::state(saved);
 check(saved.out.size()==8+sizeof g_paths+sizeof g_stat+sizeof g_tags+sizeof g_scan);
 saved.tag("following");
 render_reset();
 state::Reader loaded(saved.out.data(),saved.out.size());
 gif::state(loaded);
 loaded.tag("following");
 check(g_paths[3].active && g_paths[3].loop==2);
 const std::array<std::uint64_t,10> path_tail{0,0,0,0,0,0,0x1000000000008001ull,10,0x80,0};
 gs::writes.clear();
 render(3,reinterpret_cast<const std::uint8_t *>(path_tail.data()),5);
 check(!g_paths[3].active);
 check(gs::writes==std::vector<std::pair<unsigned,std::uint64_t>>{{15,0},{15,0},{15,0},{10,0x80}});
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
  q::who=q::Role::Ingress;gif::set_path3_masked(true);q::who=q::Role::Emulation;
  std::memcpy(g_spr,fade.data(),f::bytes);
  std::memcpy(g_spr+f::bytes,fade.data(),f::bytes);
  scratch_revision::written(0,2*f::bytes);
  if(claim) f::authored(kScratchpadBase+f::bytes,{g_spr+f::bytes,f::bytes});
  if(aba) scratch_revision::written(f::bytes,1);
  dma_fixture::deliver(2,0x80000000u,2*f::qwords);
  check(q::ingress_messages.size()==1 && q::render_messages.empty());
  check(gif::stream_bytes(3,2*f::qwords,q::ingress_messages.front().bytes.size())==2*f::bytes);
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
 std::cout<<"Ordered frame fade: duplicate tag, masked ingress, interposed PATH1, ABA and late refusal preserve PATH3 writes.\n";
}

void compact_hse_pair() {
 namespace np=at1::native_packets;
 namespace hse=at1::hse_sprite;
 const auto sprite=[](unsigned x,unsigned alpha) {
  const std::array<std::uint64_t,14> q{
   hse::tag,hse::regs,hse::tex0,0,0x0000008000000080ull,(std::uint64_t(alpha)<<32)|0x80,
   0x0000005000000040ull,0,0x0000820000000000ull|x,0x00000ff00ffffff0ull,
   0x0000015000000140ull,0,0x0000830000000000ull|(x+128),0x00000ff00ffffff0ull};
  std::array<std::uint8_t,hse::bytes> bytes{};
  std::memcpy(bytes.data(),q.data(),bytes.size());
  return bytes;
 };
 const auto p=packet(88), p2=packet(89);
 const auto a=sprite(0x6e00,143), b=sprite(0x7000,144);
 const std::array<std::uint64_t,4> middle{0x1000000000000001ull,0xeull,77,0x1aull}; // no EOP
 constexpr unsigned first=80, second=first+hse::bytes+sizeof middle;
 constexpr unsigned last=second+hse::bytes, size=last+80;
 for(unsigned mode:{1u,2u})for(unsigned base:{0u,8192u})for(bool stale:{false,true}) {
  fresh(mode);
  ps2::gs::hse_positions.clear();ps2::gs::hse_values.clear();
  auto *scratch=ps2::g_spr+base;
  ps2::scratch_revision::written(base,size);
  std::memcpy(scratch+first,a.data(),a.size());
  std::memcpy(scratch+first+a.size(),middle.data(),sizeof middle);
  std::memcpy(scratch+second,b.data(),b.size());
  stage(base,p);stage(base+last,p2);
  np::stage_hse(base+first,{scratch+first,a.size()});
  np::stage_hse(base+second,{scratch+second,b.size()});
  if(stale) {
   ps2::scratch_revision::written(base+first,1);
   ps2::scratch_revision::written(base+second,1);
  }
  ps2::dma_fixture::deliver(2,0x80000000u|base,size/16);
  if(mode==2) {
   const auto &ingress=ps2::gs::queue::ingress_messages;
   check(ingress.size()==1 && ingress.front().arg0==3 && ingress.front().arg1==size/16);
   check(std::equal(scratch,scratch+size,ingress.front().bytes.data()));
   std::memset(scratch,0xfe,size);
   drain(true);
  }
  const auto &render=ps2::gs::queue::render_messages;
  check(render.size()==1 && render.front().type==ps2::gs::queue::kGifNative && render.front().arg1==size/16);
  check(render.front().arg0==(stale?3:np::kCompactPath3));
  const auto &wire=render.front().bytes;
  if(!stale) {
   constexpr unsigned original=size+sizeof(np::WireClaims)+4*sizeof(np::Claim);
   check(wire.size()==original-172);
   check(std::search(wire.begin(),wire.end(),a.begin(),a.end())==wire.end());
   check(std::search(wire.begin(),wire.end(),b.begin(),b.end())==wire.end());
   Message decoded;
   std::array<std::uint8_t,np::kBankBytes> storage;
   check(np::decode_compact(size/16,wire,storage,decoded));
   check(decoded.hse_count==2 && decoded.hse[0].offset==first && decoded.hse[1].offset==second);
   check(decoded.claim_count==4 && decoded.claims[0].offset==0 && decoded.claims[3].offset==last);
   check(std::equal(p.begin(),p.end(),decoded.packet.begin()));
   check(std::equal(p2.begin(),p2.end(),decoded.packet.begin()+last));
   auto corrupt=wire;
   corrupt[sizeof(std::uint32_t)]-=16; // overlaps the prior real GIF tag
   corrupt[sizeof(std::uint32_t)+sizeof(np::CompactHse)]-=16; // maintain byte order
   check(!np::decode_compact(size/16,corrupt,storage,decoded));
   corrupt=wire;
   corrupt[sizeof(std::uint32_t)+2*sizeof(np::CompactHse)]=2; // clean framing, predecessor swallows hole
   check(!np::decode_compact(size/16,corrupt,storage,decoded));
  }
  std::memset(scratch,0xfe,size);
  if (mode==2 && base==8192 && !stale) ps2::gs::g_gsseq="1";
  flush();
  ps2::gs::g_gsseq=nullptr;
  check(ps2::gs::native_draws==2);
  if(stale) {check(ps2::gs::hse_values.empty());continue;}
  const auto &values=ps2::gs::hse_values;
  check(values.size()==4);
  for(unsigned i=0;i<4;++i) {
   const unsigned x=(i<2?0x6e00:0x7000)+(i%2)*128;
   const unsigned y=0x8200+(i%2)*256;
   const auto rgba=(0x3f800000ull<<32)|0x808080ull|(std::uint64_t(143+i/2)<<24);
   const auto uv=(i%2)?0x1500140ull:0x500040ull;
   check(values[i]==std::tuple{x,y,0xffffffu,255u,rgba,uv});
  }
  const auto &pos=ps2::gs::hse_positions;
  check(ps2::gs::native_positions.front()<pos.front() && pos.back()<ps2::gs::native_positions.back());
  check(ps2::gs::writes[pos[0]-1]==std::pair<unsigned,std::uint64_t>{6,hse::tex0});
  check(ps2::gs::writes[pos[2]-3]==std::pair<unsigned,std::uint64_t>{0x1a,77});
  check(ps2::gs::writes[pos[2]-1]==std::pair<unsigned,std::uint64_t>{6,hse::tex0});
  check(!ps2::gif::g_paths[3].active && !ps2::gif::g_held.mid_packet);
 }
}

void mixed_enter_tim2() {
 using namespace ps2;
 namespace q=ps2::gs::queue;
 namespace enter=at1::deferred_enter;
 enter::Geometry shape{1728*16+19,1824*16+23,320,352,0x123456,64,{}};
 for(int y=0;y<15;++y)for(int x:{1,5,9})shape.spans.push_back({x,y,x+2,y+1});
 const auto a=enter::draw(shape);check(bool(a));
 const auto submit=[](std::span<const std::uint8_t> before,const enter::Draw &draw,
                       std::span<const std::uint8_t> after) {
  std::array<std::uint8_t,8192> packet{};
  const auto logical=(1+2*draw.tail.spans)*16;
  std::copy(before.begin(),before.end(),packet.begin());
  std::copy(after.begin(),after.end(),packet.begin()+before.size()+logical);
  const enter::Operation op{unsigned(before.size()),logical,draw};
  return gif::transfer_deferred(std::span(packet).first(before.size()+logical+after.size()),{&op,1});
 };

 bool mixed_id_refused=false;
 try {
  gif::render_native_queued(reinterpret_cast<const std::uint8_t *>(&*a),0,sizeof(*a),true);
 } catch(const std::logic_error &) {mixed_id_refused=true;}
 check(mixed_id_refused);
 constexpr unsigned bytes=91*16;
 std::array<std::uint8_t,bytes> original{};
 shape.write(original.data());
 auto other=shape;
 other.x+=32;
 const auto b=enter::draw(other);check(bool(b));
 fresh(0);
 gif::render(3,original.data(),91);
 const auto stock=gs::writes;

 fresh(2);
 const auto mask=[](bool value){q::who=q::Role::Ingress;gif::set_path3_masked(value);q::who=q::Role::Emulation;};
 const auto one=[&] {mask(false);mask(true);drain(false);q::who=q::Role::Emulation;};
 mask(true);
 check(submit({},*a,{}));
 const at1_tim2_transfer::Setup setup{0x0201001000000000ull,8ull|(2ull<<32),2};
 std::array<std::uint8_t,32> pixels{};
 q::post(q::kScratchUpload,3,q::tim2_setup,&setup,sizeof setup);
 q::post(q::kScratchUpload,3,q::tim2_pixels,pixels.data(),pixels.size());
 check(submit({},*b,{}));
 std::array<std::uint8_t,48> movie{};
 movie.front()=55;
 q::post(q::kScratchUpload,3,q::movie_upload,movie.data(),movie.size());
 const std::array<std::uint64_t,4> raw{0x1400000000008001ull,1,71,0};
 gif::transfer(3,reinterpret_cast<const std::uint8_t *>(raw.data()),2);
 drain(true);q::who=q::Role::Emulation;
 const auto &held=gif::g_held;
 check(held.uploads.size()==5 && held.uploads[0].offset==0 && held.uploads[1].offset==0 &&
       held.uploads[2].offset==0 && held.uploads[3].offset==pixels.size() &&
       held.uploads[4].offset==pixels.size());
 one();check(gs::writes==stock && gs::image_qwords==0);
 one();check(gs::writes.size()==stock.size()+4 && gs::image_qwords==2);
 check(gs::image_sources==std::vector<at1_tim2_transfer::SourceIdentity>{{}});
 one();check(gs::writes.size()==2*stock.size()+4 && gs::image_qwords==2);
 one();check(gs::writes.back()==std::pair<unsigned,std::uint64_t>{127,55} && gs::image_qwords==2);
 one();check(gs::writes.back()==std::pair<unsigned,std::uint64_t>{1,71} && held.empty());

 // A partial predecessor cannot publish Enter. A real one-byte read copies
 // only that byte. An overlapping store revokes splicing, preserving other
 // logical bytes until a real read and preserving the store itself.
 fresh(0);
 constexpr unsigned offset=64;
 std::fill_n(g_spr+offset,bytes,0xa5);
 check(enter::reserve(offset,shape));
 const auto before=scratch_revision::snapshot64(offset);
 check(ld8(kScratchpadBase+offset)==original[0] && g_spr[offset+1]==0xa5);
 check(scratch_revision::snapshot64(offset).revision==before.revision);
 scratch_revision::written(offset+8,1);
 g_spr[offset+8]=0xd7;
 check(!enter::complete_bank(0x80000000u,offset+bytes) && g_spr[offset+9]==0xa5);
 check(*scratch_bytes(offset+8,1)==0xd7 && g_spr[offset+9]==0xa5);
 check(*scratch_bytes(offset+9,1)==original[9] && g_spr[offset+8]==0xd7);
 const auto *tag=reinterpret_cast<const std::uint8_t *>(raw.data());
 check(!submit({tag,16},*a,{}) && gs::writes.empty());
 scratch_revision::before_overwrite(0,kScratchpadSize);
 check(std::ranges::all_of(enter::banks,[](const auto &bank) {
     return std::ranges::none_of(bank,[](const auto &entry){return bool(entry);});
 }));
}

void mixed_deferred_ranges() {
 using namespace ps2;
 namespace enter=at1::deferred_enter;
 namespace q=gs::queue;
 enter::Geometry ink{1728*16+19,1824*16+23,320,352,0x123456,64,{{1,0,3,1},{5,0,7,1},{2,2,8,3}}};
 const auto draw=enter::draw(ink);check(draw && draw->tail.spans==3);
 enter::HseSource source{{128,129,130,131},{0x8100,0x8200},{0x8200,0x8300},{0x40,0x140},{0x50,0x150},0xfffffff0,0xff0};
 constexpr unsigned ink_at=32,hse_at=32+112+32,total=hse_at+112;
 const std::array<std::uint64_t,4> raw{0x1000000000008001ull,0xe,77,0x1a};
 for (unsigned mode:{0u,1u,2u}) {
  fresh(mode);scratch_revision::before_overwrite(0,kScratchpadSize);
  dma_fixture::g_ch[2].chcr=0x101;
  std::fill_n(g_spr,kScratchpadSize,0xa5);
  std::memcpy(g_spr,raw.data(),sizeof raw);std::memcpy(g_spr+ink_at+112,raw.data(),sizeof raw);
  std::array<std::uint8_t,total> logical;std::copy_n(g_spr,total,logical.data());
  ink.write(logical.data()+ink_at);source.write(logical.data()+hse_at);
  check(enter::reserve(ink_at,ink));
  auto *sprite=enter::reserve_hse(hse_at);check(sprite);*sprite=source;
  check(enter::complete_bank(0x80000000,total).count==2);
  const auto rev=scratch_revision::snapshot64(ink_at);
  check(ld8(kScratchpadBase+ink_at)==logical[ink_at] && g_spr[ink_at+1]==0xa5);
  check(scratch_revision::matches64(rev));
  check(ld64(kScratchpadBase+hse_at+24)==0xa5a5a5a5a5a5a5a5ull);
  const auto hse_before=gs::hse_values.size();
  dma_fixture::deliver(2,0x80000000,total/16);
  // DMA owns compact values; it has not turned the bank into a raw read.
  check(g_spr[ink_at+1]==0xa5 && g_spr[hse_at+32]==0xa5);
  if (mode) flush();
  check(gs::hse_values.size()==hse_before+2 && !gif::g_paths[3].active);
  check(gs::writes.front()==std::pair<unsigned,std::uint64_t>{0x1a,77});
  check(std::ranges::equal(std::span(scratch_bytes(0,total),total),logical));
  check(scratch_revision::matches64(rev));
  // Published intervals are readable, but cannot be published a second time.
  check(!enter::complete_bank(0x80000000,total));
  scratch_revision::written(hse_at+33,1);g_spr[hse_at+33]=0xd7;logical[hse_at+33]=0xd7;
  check(std::ranges::equal(std::span(scratch_bytes(0,total),total),logical));
 }
 // Two independent coverage authors fit the unchanged two-slot bank bound.
 fresh(0);scratch_revision::before_overwrite(0,kScratchpadSize);
 check(enter::reserve(0,ink) && enter::reserve(128,ink));
 const auto third_revision=scratch_revision::snapshot64(256);
 check(!enter::reserve(256,ink) && scratch_revision::matches64(third_revision));
 auto complete=enter::complete_bank(0x80000000,240);check(complete.count==2);
 // Replacing a full-write prompt by a sparse writer preserves the prompt's
 // three unwritten lanes, even when its other bytes were never read.
 complete.leases[0]->detached=true;
 std::array<std::uint8_t,112> old{},expected{};ink.write(old.data());expected=old;source.write(expected.data());
 auto *replacement=enter::reserve_hse(0);check(replacement);*replacement=source;
 check(std::ranges::equal(std::span(scratch_bytes(0,112),112),expected));
 scratch_revision::invalidate();check(!enter::complete_bank(0x80000000,240));
 std::array<std::uint8_t,112> second{};ink.write(second.data());
 check(std::ranges::equal(std::span(scratch_bytes(128,112),112),second));
 // Wrapped reads and stores retain both banks' logical bytes.
 scratch_revision::before_overwrite(0,kScratchpadSize);
 check(enter::reserve(0,ink));replacement=enter::reserve_hse(kScratchpadSize-112);check(replacement);*replacement=source;
 scratch_revision::before_access(kScratchpadSize-8,24);
 check(g_spr[0]==old[0] && g_spr[15]==old[15]);
 scratch_revision::written(kScratchpadSize-8,24);
 check(!enter::complete_bank(0x80000000,112));
 // An invalid later interval refuses the entire batch before its first draw.
 fresh(2);std::array<std::uint8_t,256> packet{};
 const std::array<enter::Operation,2> bad{{{0,112,*draw},{96,112,*draw}}};
 check(!gif::transfer_deferred(packet,bad) && q::ingress_messages.empty() && q::render_messages.empty() && gs::writes.empty());
 const std::array<enter::Operation,2> good{{{0,112,*draw},{112,112,*draw}}};
 check(gif::transfer_deferred(std::span(packet).first(224),good));
 check(q::ingress_messages.size()==2);
 auto damaged=q::ingress_messages.front().bytes;
 at1::native_packets::OperationHeader header;std::memcpy(&header,damaged.data(),sizeof header);
 check(header.kind==at1::native_packets::OperationKind::coverage && header.logical_bytes==112);
 header.kind=static_cast<at1::native_packets::OperationKind>(99);std::memcpy(damaged.data(),&header,sizeof header);
 bool rejected=false;try {gif::decode_deferred(damaged.data(),damaged.size());} catch(const std::logic_error &){rejected=true;}
 check(rejected);flush();
 dma_fixture::g_ch[2].chcr=1;
 scratch_revision::before_overwrite(0,kScratchpadSize);
}

void generic_tim2_descriptors() {
 using namespace ps2;
 namespace tim=at1_tim2_transfer;
 namespace q=gs::queue;
 const auto packet=[](unsigned p,const tim::Setup &setup) {const auto wire=setup.wire();std::memcpy(g_ram+p,wire.data(),sizeof wire);};
 struct Resource {unsigned id,format,width,height,pitch;};
 // Both historical resources and independent CT32/CT24/T4/CT16S descriptors.
 const std::array resources{Resource{63,0x24,256,128,4},Resource{785,0x13,256,128,4},
     Resource{9,0,64,32,1},Resource{204,1,32,17,1},Resource{1201,0x14,128,64,2},Resource{27,0x0a,64,16,1}};
 for (const auto &r:resources) for (unsigned mode:{1u,2u}) for (bool palette:{false,true}) for (unsigned selector:{0u,1u,3u}) {
  fresh(mode);
  const unsigned desc=0xadeae0+r.id*320,base=0x1400000,header=desc+(palette?208:112);
  std::fill_n(g_ram+desc,320,0);
  const auto format=palette?2u:r.format,width=palette?8u:r.width,height=palette?2u:r.height,pitch=palette?1u:r.pitch;
  const unsigned qwc=(width*height*tim::transfer_bits(format)+127)/128;
  const unsigned destination=0x2000u-selector*32u; // relocation does not rename the source object
  const tim::Setup setup{(std::uint64_t(format)<<56)|(std::uint64_t(pitch)<<48)|(std::uint64_t(destination)<<32),
                         width|(std::uint64_t(height)<<32),qwc};
  check(setup.valid());packet(header,setup);
  st16(desc+8,r.format);st16(desc+10,2);st16(desc+22,r.width);st16(desc+24,r.height);st16(desc+82,1);
  st16(desc+304,selector);st16(desc+306,7); // other cached selector is not the submitted bank
  const auto pixels=base+selector*qwc*16;
  st32(desc+(palette?4:0),destination);st32(desc+(palette?100:96),pixels);
  for(unsigned i=0;i<qwc*16;++i)g_ram[pixels+i]=std::uint8_t(i*53+selector);
  Cpu c{};c.r[16].w[0]=0x30000000u|desc;c.r[4].w[0]=0x20000000u|header;c.r[5].w[0]=0x30000000u|pixels;
  {
   tim::Scope scope(c,palette);check(tim::active && !tim::active->header_sent);
   check(!gif::try_tim2_upload(header+16,g_ram+header,6) && q::ingress_messages.empty() && q::render_messages.empty());
   check(gif::try_tim2_upload(header,g_ram+header,6) && tim::active->header_sent);
   check(!gif::try_tim2_upload(pixels+16,g_ram+pixels,qwc));
   check(gif::try_tim2_upload(pixels,g_ram+pixels,qwc));
  }
  check(!tim::active);
  const std::vector<std::uint8_t> expected(g_ram+pixels,g_ram+pixels+qwc*16);
  std::fill_n(g_ram+pixels,qwc*16,0xff); // the queue owns the submitted palette/image
  st16(desc+304,selector+1); // queued identity also survives source mutation
  flush();check(gs::image_bytes==expected);
  check(gs::image_sources==std::vector<tim::SourceIdentity>{{desc,unsigned(palette),0}});
  check(gs::image_qwords==qwc && !gif::g_paths[3].active && gif::g_paths[3].loop==qwc);
  check(gs::writes.size()==4 && gs::writes[0]==std::pair<unsigned,std::uint64_t>{0x50,setup.buf} &&
        gs::writes[2]==std::pair<unsigned,std::uint64_t>{0x52,setup.rect});
  c.r[16].w[0]=desc+320;
  {tim::Scope wrong_descriptor(c,palette);check(!tim::active);}
 }
 // Split IMAGE uses the same open transfer. Native admission can refuse the
 // fragment without losing the admitted setup or repeating its GS writes.
 for (bool masked:{false,true}) {
  fresh(2);
  constexpr unsigned desc=0xadeae0+42*320,header=desc+112,pixels=0x1400000;
  const tim::Setup setup{0x0001200000000000ull,8ull|(4ull<<32),8};
  packet(header,setup);st16(desc+8,0);st16(desc+22,8);st16(desc+24,4);st16(desc+82,1);st32(desc+96,pixels);
  for(unsigned i=0;i<128;++i)g_ram[pixels+i]=std::uint8_t(i*37);
  const std::vector<std::uint8_t> expected(g_ram+pixels,g_ram+pixels+128);
  Cpu c{};c.r[16].w[0]=desc;c.r[4].w[0]=header;c.r[5].w[0]=pixels;
  if(masked){q::who=q::Role::Ingress;gif::set_path3_masked(true);q::who=q::Role::Emulation;}
  {
   tim::Scope scope(c,false);check(tim::active);
   check(gif::try_tim2_upload(header,g_ram+header,6));
   check(!gif::try_tim2_upload(pixels,g_ram+pixels,4));gif::transfer(3,g_ram+pixels,4);
   check(!gif::try_tim2_upload(pixels+64,g_ram+pixels+64,4));gif::transfer(3,g_ram+pixels+64,4);
  }
  std::fill_n(g_ram+pixels,128,0xee);drain(true);
  if(masked){check(gs::image_bytes.empty());gif::set_path3_masked(false);}
  drain(false);check(gs::image_bytes==expected && !gif::g_paths[3].active && gs::writes.size()==4);
  check(gs::image_sources==std::vector<tim::SourceIdentity>{{desc,0,0}});
 }
 // Extent, format, pitch, payload size and unexpected setup operations refuse.
 check(!tim::Setup{0x1304000000000000ull,256ull|(128ull<<32),2047}.valid());
 check(!tim::Setup{0x1301000000000000ull,256ull|(128ull<<32),2048}.valid());
 check(!tim::Setup{0x3f04000000000000ull,256ull|(128ull<<32),2048}.valid());
 check(!tim::valid_payload(0) && !tim::valid_payload(17) && !tim::valid_payload(0x80000));
 check(!tim::SourceIdentity{0,1,0}.valid() && !tim::SourceIdentity{16,0,1}.valid());
 check(!tim::SourceIdentity{17,1,0}.valid() && !tim::SourceIdentity{kRamSize,1,0}.valid());
}

int main(){try{
 mixed_deferred_ranges();
 generic_tim2_descriptors();
 mixed_enter_tim2();
 ordered_frame_fade();
 gif_state_continuation();
 at1::native_ui::packet_consumer::consume.store(ps2::gs::consume_native_packet);
 at1::native_ui::packet_consumer::invalidate_claims.store(at1::native_packets::reset);
 compact_hse_pair();
 for(unsigned mode=0;mode<3;++mode)for(unsigned offset:{0u,8192u})for(unsigned seed=0;seed<16;++seed){
  fresh(mode);auto p=packet(seed);stage(offset,p);ps2::dma_fixture::deliver(2,0x80000000|offset,5);
  const auto native_held_before_pump=held_state();
  const auto native_scan_before_pump=scan_state(ps2::gif::g_scan[3]);
  if(mode==2){
   const auto &scan=ps2::gif::g_scan[3];
   check(!scan.active && scan.loop==1 && scan.nloop==1 && scan.nreg==8 &&
         scan.reg==0 && scan.flg==1 && scan.regs==0xf5353160ull);
   check(ps2::gs::queue::ingress_messages.size()==1 && ps2::gs::queue::render_messages.empty());
  }
  if(mode){
   const auto &q=mode==2?ps2::gs::queue::ingress_messages:ps2::gs::queue::render_messages;
   check(q.size()==1 && q.front().type==ps2::gs::queue::kGifNative && q.front().bytes.size()==112);
   check(std::equal(p.begin(),p.end(),q.front().bytes.begin()));
  }
  // Rewrite source BEFORE queued consumers: they must use their owned original.
  ps2::scratch_revision::written(offset,80);std::memset(ps2::g_spr+offset,0xff,80);
  if(mode==2){const auto original=ps2::gs::queue::ingress_messages.front().bytes;drain(true);
   check(ps2::gs::queue::render_messages.size()==1 && ps2::gs::queue::render_messages.front().bytes==original);}
  flush();
  const auto native_held_after_pump=held_state();
  const auto native_scan_after_pump=scan_state(ps2::gif::g_scan[3]);
  check(ps2::gs::native_draws==1);check(ps2::gs::writes==expected(p));check(!ps2::gif::g_paths[3].active);check(ps2::gif::g_tags[3][1]==1);
  // The original transfer/out owners scan on EE before posting to ingress. Match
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
  if(mode==2)check(ps2::gs::queue::ingress_messages.size()==1);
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
   // release belongs to the ingress owner when ingress transport is enabled.
   ps2::gs::queue::who=mode==2?ps2::gs::queue::Role::Ingress:ps2::gs::queue::Role::Emulation;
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
  auto &q=mode==2?ps2::gs::queue::ingress_messages:ps2::gs::queue::render_messages;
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
  if(mode==2)check(ps2::gs::queue::ingress_messages.size()==1);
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
 auto bad=messages[1];auto corrupt=p;corrupt[24]^=1;bad.packet=corrupt;
 ps2::gif::render_native(bad);ps2::gif::render_native(messages[1]);check(ps2::gs::native_draws==1);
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
    const auto &queue=test.mode==2?ps2::gs::queue::ingress_messages:ps2::gs::queue::render_messages;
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
    ps2::gs::queue::who=ps2::gs::queue::Role::Ingress;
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
 std::cout<<"PASS "<<checks<<" checks / "<<cases<<" cases; actual DMA/GIF/callback bodies, owned EE-ingress-render transport including battle HSE, no gameplay/GPU claim\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
#endif
