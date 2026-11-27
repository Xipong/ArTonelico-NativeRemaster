#include "at1_scene_capture.hpp"
#include "at1_model_transport.hpp"
#include "at1_native_ui.hpp"
#include "at1_native_packets.hpp"
#include "at1_hud_packets.hpp"
#include "at1_new_game_transition.hpp"
#include "at1_backdrop.hpp"
#include "at1_qmap_motion.hpp"
#include "gs/gs.hpp"
#include "gs/queue.hpp"
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <vector>
namespace p=ps2::at1_scene_provenance;
using ps2::Reg128;
using ps2::load;
namespace at1_geometry=ps2::at1_geometry;
namespace at1_scene_capture=ps2::at1_scene_capture;
namespace at1_backdrop=ps2::at1_backdrop;
namespace at1_qmap_atlas=ps2::at1_qmap_atlas;
namespace atlas_dma=ps2::atlas_dma;
namespace motion_ingress=ps2::motion_ingress;
namespace gs=ps2::gs;
at1_geometry::Pending g_native_geometry[4];
std::uint64_t g_last_tag[4][2]{};
namespace ps2::gs {
State g_state{};unsigned g_writes[128]{};unsigned g_primitives{};const char *g_gsseq=nullptr;
std::vector<std::array<Vertex,2>> draws;
bool gpu_on(){return true;}
void (*title_replay)(const State &,const Vertex *)=nullptr;
void (*fmv_kick)(const State &,const Vertex *)=nullptr;
namespace trace {
bool g_any=false;
void observe_draw(const State &,int){std::abort();}
}
// This transport fixture never installs the separate authored backdrop owner.
const at1_new_game_transition::OldBand *g_new_game_band_kick{};
void report_new_game_band(const char *, unsigned) { std::abort(); }
namespace gpu {
void draw(const State&,const Vertex*v,int n){assert(n==2);draws.push_back({v[0],v[1]});}
bool draw_authored_rgb24_band(const State &, const Vertex *, std::span<const std::uint8_t>) { std::abort(); }
}
void write(std::uint32_t reg,std::uint64_t value){if(reg==0){g_state.prim=value;g_state.count=0;}else if(reg==6)g_state.ctx[0].tex0=value;}
void write_packed_generic(std::uint32_t reg,const Reg128&q){write(reg,q.d[0]);}
/* ACTUAL_GS */
void write_backdrop_fan(const std::uint8_t *){std::abort();}
void write_field_fan(const std::uint8_t *,unsigned,bool,const at1_backdrop::field_motion::Tag &){std::abort();}
}
/* ACTUAL_WALK */
struct Sink {
 int path=3;const p::Message *scene=nullptr;const p::Claim *scene_claim=nullptr;
 const std::uint8_t *native_batch=nullptr;
 std::span<const at1::native_packets::Claim> native_claims{};
 at1::hud_packets::Walker hud{};
 /* ACTUAL_TAG */
 void tag(const Path&p,const Reg128&q){g_last_tag[path][0]=q.d[0];ps2::gs::g_state.q=1.0f;if(((q.d[0]>>46)&1)&&p.flg==0)ps2::gs::write(0,(q.d[0]>>47)&0x7ff);}
 static bool runs(std::uint64_t,unsigned){return true;}
 void packed(unsigned reg,const Reg128&q){ps2::gs::packed_one(reg,q);}
 void reglist(unsigned reg,std::uint64_t value){ps2::gs::write(reg,value);}
 void image(const std::uint8_t*,unsigned){}
 /* ACTUAL_NATIVE_PACKET */
 /* ACTUAL_RUN */
};
namespace transport {
using namespace ps2;using GsSink=::Sink;
Path g_paths[4],g_scan[4];bool ready=true;unsigned scans=0,fallbacks=0;std::vector<std::uint8_t> fallback_bytes;
bool native_ui_transfer_ready(){return ready;}
std::uint32_t packet_length(const std::uint8_t*,std::uint32_t n){return n;} // hold accounting controlled separately
void scan(Path&,const std::uint8_t*,unsigned){++scans;}
void transfer(int,const std::uint8_t *bytes,unsigned qwc){++fallbacks;fallback_bytes.assign(bytes,bytes+qwc*16);}
void render(int,const std::uint8_t *bytes,unsigned qwc){++fallbacks;Sink sink;walk(g_paths[3],bytes,qwc,sink);}
void render_scene(const p::Message&);
/* ACTUAL_TRANSPORT */
}
int main(){
 using namespace ps2;
 p::configure(true);p::Message message{};message.serial=p::next_serial;message.qwc=14;message.count=1;message.claims[0].offset=112;message.claims[0].identity={1,100,3,0x1a00000,0x1800000,7};
 std::array<std::uint32_t,28> packet{};auto put64=[&](unsigned i,std::uint64_t v){std::memcpy(packet.data()+i,&v,8);};
 put64(0,0x60ab400000008001ull);put64(2,0xffffffffff535316ull);put64(4,0x1234);
 packet[8]=1;packet[9]=2;packet[10]=3;packet[11]=128;
 packet[12]=16;packet[13]=32;packet[16]=100;packet[17]=200;packet[18]=17;
 packet[20]=48;packet[21]=64;packet[24]=300;packet[25]=400;packet[26]=17;
 std::memcpy(message.stream.data(),packet.data(),112);std::memcpy(message.stream.data()+112,packet.data(),112);std::memcpy(message.claims[0].packet.data(),packet.data(),112);
 assert(p::valid_message(message));
 // Exact production ring implementation, two independent ownership transfers.
 gs::queue::Ring vu,render;vu.start(65536);render.start(65536);
 vu.post(gs::queue::kGifScene,3,message.qwc,&message,sizeof message);
 auto pristine=message;message.stream.fill(0);gs::queue::Header h;const std::uint8_t *bytes;
 assert(vu.peek(h,bytes)&&h.type==gs::queue::kGifScene&&h.bytes==sizeof message);
 render.post(gs::queue::kGifScene,h.arg0,h.arg1,bytes,h.bytes);vu.pop(h);
 assert(render.peek(h,bytes));p::Message delivered;std::memcpy(&delivered,bytes,sizeof delivered);render.pop(h);
 assert(delivered.stream==pristine.stream&&p::valid_message(delivered));
 gs::g_state={};gs::draws.clear();Path original{};Sink baseline;walk(original,delivered.stream.data(),delivered.qwc,baseline);
 const auto expected_state=gs::g_state;const auto expected=gs::draws;assert(expected.size()==2);
 gs::g_state={};gs::draws.clear();Path observed{};Sink sink;sink.scene=&delivered;
 assert(p::render_begin(delivered));walk(observed,delivered.stream.data(),delivered.qwc,sink);
 assert(!std::memcmp(&expected_state,&gs::g_state,sizeof expected_state));assert(gs::draws.size()==expected.size());
 assert(!std::memcmp(expected.data(),gs::draws.data(),expected.size()*sizeof(expected[0])));
 assert(p::primitive_count==1&&p::primitives[0].offset==112&&p::primitives[0].identity.actor_slot==3);
 assert(p::primitives[0].vertices[0]==100&&p::primitives[0].vertices[10]==300);
 assert(!p::render_begin(delivered)); // repeated queue envelope cannot reattribute
 // Every fragment split: no claim across a split packet; original parsing/state
 // and draws remain byte-identical. Only the claimed packet at a real boundary
 // fully contained in a transfer can attribute.
 for(unsigned split=1;split<14;++split){
  gs::g_state={};gs::draws.clear();Path path{};Sink partial;partial.scene=&delivered;const auto before=p::primitive_count;
  walk(path,delivered.stream.data(),split,partial);partial.scene_claim=nullptr;
  walk(path,delivered.stream.data()+split*16,14-split,partial);
  assert(!std::memcmp(&expected_state,&gs::g_state,sizeof expected_state)&&gs::draws.size()==2);
  if(split>7)assert(p::primitive_count==before);
 }
 // A claim pointing at equal bytes inside an active predecessor is not a tag.
 gs::g_state={};Path predecessor{};predecessor.active=true;predecessor.flg=2;predecessor.nloop=14;
 Sink hidden;hidden.scene=&delivered;auto before=p::primitive_count;walk(predecessor,delivered.stream.data(),14,hidden);assert(p::primitive_count==before);
 // Execute production envelope routing with controlled hold status.
 delivered.serial=100;p::configure(true);gs::g_state={};transport::render_scene(delivered);
 assert(p::primitive_count==1);const auto count=p::primitive_count;
 transport::render_scene(delivered);assert(p::primitive_count==count); // original bytes still render
 delivered.serial=101;transport::g_paths[1].active=true;transport::render_scene(delivered);assert(p::primitive_count==count);transport::g_paths[1]={};
 transport::ready=false;transport::transfer_scene(delivered);transport::ready=true;
 assert(transport::fallback_bytes==std::vector<std::uint8_t>(delivered.stream.begin(),delivered.stream.begin()+224));
 // Actual EE -> VU -> render branches, including per-hop owned payload copies.
 gs::queue::vu().start(65536);gs::queue::render().start(65536);gs::queue::role()=gs::queue::Role::Emulation;
 transport::transfer_scene(delivered);assert(gs::queue::vu().peek(h,bytes)&&h.type==gs::queue::kGifScene);
 p::Message vu_message;std::memcpy(&vu_message,bytes,sizeof vu_message);gs::queue::vu().pop(h);
 gs::queue::role()=gs::queue::Role::Vu;transport::transfer_scene(vu_message);assert(gs::queue::render().peek(h,bytes)&&h.type==gs::queue::kGifScene);
 p::Message render_message;std::memcpy(&render_message,bytes,sizeof render_message);gs::queue::render().pop(h);
 gs::queue::role()=gs::queue::Role::Render;transport::render_scene(render_message);assert(p::primitive_count==count+1&&transport::scans==1);
 // Exact actual GIF path and GS kick with renderer admission/refusal. Only
 // documentary data vary: the original state/vertices must retire the same.
 namespace actor=at1_scene_capture::actor_motion;
 const auto mark=[&](unsigned w,unsigned keep,unsigned data) {packet[w]|=data<<keep;};
 mark(8,8,actor::magic);mark(10,8,0x3fu|(actor::max_parts<<8)); // scale bits = 1.f
 mark(9,8,0x800000u);mark(11,8,1u);mark(21,14,actor::guard);
 static unsigned candidate_count{};
 static bool accepted{};
 at1_geometry::consumer=+[](const gs::State &s,const at1_geometry::Draw &draw) {
  ++candidate_count;
  assert(s.ctx[0].tex0==0x1234&&draw.header.tex0==0x1234&&draw.header.x_scale==1.f);
  assert(draw.motion_part==(actor::actor_namespace|(std::uint64_t(actor::max_parts)<<2))&&draw.motion_lifetime==1);
  assert(draw.vertices[0].u==16.f&&draw.vertices[1].z==17&&draw.vertices[1].fog==79);
  return accepted;
 };
 gs::g_state={};gs::g_state.fog=79ull<<56;gs::g_state.prmodecont=1;
 const auto initial=gs::g_state;
 const auto *stamped=reinterpret_cast<const std::uint8_t *>(packet.data());
 const auto census=motion_ingress::Range::parse("24:24");
 assert(!motion_ingress::Range::parse("24:88").first && !motion_ingress::Range::parse("24:24oops").first);
 motion_ingress::gs.turn(census,24,"gs");
 motion_ingress::gs.seal(25); // actual closing marker, intentionally different from the work tick
 gs::draws.clear();Sink typed;Path typed_path{};accepted=true;
 walk(typed_path,stamped,7,typed);assert(candidate_count==1&&gs::draws.empty());
 const auto typed_end=gs::g_state;
 gs::g_state=initial;Sink refused;Path refused_path{};accepted=false;
 walk(refused_path,stamped,7,refused);assert(candidate_count==2&&gs::draws.size()==1);
 assert(!std::memcmp(&typed_end,&gs::g_state,sizeof typed_end));
 for(unsigned cut=1;cut<7;++cut) {
  gs::g_state=initial;gs::draws.clear();Sink split;Path split_path{};
  walk(split_path,stamped,cut,split);walk(split_path,stamped+cut*16,7-cut,split);
  assert(candidate_count==2&&gs::draws.size()==1&&!std::memcmp(&typed_end,&gs::g_state,sizeof typed_end));
 }
 motion_ingress::gs.turn(census,25,"gs");
 motion_ingress::gs.turn(census,24,"gs"); // rewind must not print this range again
 motion_ingress::gs.turn(census,25,"gs");
 at1_geometry::consumer=nullptr;
 std::cout<<"PASS actual two-ring owned transport, GIF walker/packed GS vertex/kick, exact primitive binding, identical state/draws, fragments and duplicate envelope; NOT interpolation\n";
}
