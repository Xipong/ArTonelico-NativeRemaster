#include "at1_native_packets.hpp"
#include "ps2/memory.hpp"
#include <deque>
#include <iostream>
#include <stdexcept>
#include <tuple>
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
namespace ee::live {bool loaded=false;bool has_loaded_libraries(){return loaded;}}
namespace gif {
void render(int,const std::uint8_t*,std::uint32_t);void transfer(int,const std::uint8_t*,std::uint32_t);
void render_native(const at1::native_packets::Message&);void transfer_native(const at1::native_packets::Message&);
void render_reset();bool native_packet_render_ready();
void end_runaway_kick(unsigned){throw std::runtime_error("unexpected runaway");}
}
namespace gs {
struct State {float q=0;}g_state;
unsigned native_draws=0,image_qwords=0;bool reject_gpu=false,trace=false;
std::vector<std::pair<unsigned,std::uint64_t>> writes;
void write(unsigned reg,std::uint64_t value){writes.emplace_back(reg,reg==15?0:value);}
void write_packed(unsigned reg,const Reg128&q){write(reg,q.d[0]);}
void write_packed_run(const std::uint8_t*,unsigned,std::uint64_t,unsigned,unsigned){throw std::runtime_error("PACKED run");}
void write_image(const std::uint8_t*,unsigned n){image_qwords+=n;}
void signal(unsigned,std::uint64_t){}void note_transfer(unsigned,std::uint64_t){}
namespace external {
bool on=false;bool selected(){return on;}void gif_soft_reset(unsigned){}
void note_write(unsigned reg,std::uint64_t value){write(reg,value);}
void gif(int,const std::uint8_t*,unsigned){}
}
namespace queue {
enum Type {kGif,kGifNative,kGifReset};enum class Role {Emulation,Vu,Render};
struct Item {Type type;unsigned arg0,arg1;std::vector<std::uint8_t> bytes;};
std::deque<Item> vu_messages,render_messages;bool on=false,vu_on=false;Role who=Role::Emulation;
bool active(){return on;}bool vu_active(){return vu_on;}Role &role(){return who;}
void post(Type type,unsigned a,unsigned b,const void*data,unsigned bytes){
 const auto*p=static_cast<const std::uint8_t*>(data);Item item{type,a,b,{}};
 if(bytes)item.bytes.assign(p,p+bytes);
 (who==Role::Emulation&&vu_on?vu_messages:render_messages).push_back(std::move(item));
}
}
bool native_sprite_ready(){return !trace;}
namespace gpu {bool draw_native_ui(State&,const at1::native_ui::Canvas&c){if(reject_gpu||!at1::native_ui::valid(c))return false;++native_draws;return true;}}
void retire_native_texture(const at1::native_ui::Canvas&c){
 const auto&t=c.texture_tail;write(0,0x156);write(6,t.tex0);write(1,t.rgbaq);write(3,t.uv0);write(5,t.xyz0);write(3,t.uv1);write(5,t.xyz1);write(15,0);
}
std::uint64_t g_native_ui_accepted=0;
/* ACTUAL_CONSUME */
}
namespace gif {
/* ACTUAL_GIF */
}
namespace vif {void transfer(unsigned,const std::uint8_t*,unsigned){throw std::runtime_error("unexpected VIF");}}
namespace dma_fixture {
struct Channel {unsigned sadr=0;}g_ch[10];
const std::uint8_t*source(unsigned a){return(a&0x80000000)?g_spr+(a&16383):g_ram+(a&(kRamSize-16));}
/* ACTUAL_DMA */
}
}
namespace {
unsigned checks=0,cases=0;
void check(bool b){++checks;
 if(!b)throw std::runtime_error("check "+std::to_string(checks)+" case "+std::to_string(cases));}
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
void fresh(unsigned mode){
 ++cases;at1::native_packets::reset();ps2::scratch_revision::invalidate();
 ps2::gs::writes.clear();ps2::gs::native_draws=0;ps2::gs::image_qwords=0;ps2::gs::reject_gpu=false;ps2::gs::trace=false;ps2::gs::external::on=false;ps2::ee::live::loaded=false;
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
 if(item.type==ps2::gs::queue::kGifNative){check(item.bytes.size()==sizeof(Message));Message m;std::memcpy(&m,item.bytes.data(),sizeof m);
 if(vu)ps2::gif::transfer_native(m);else ps2::gif::render_native(m);}
 else if(item.type==ps2::gs::queue::kGif){if(vu)ps2::gif::transfer(int(item.arg0),item.bytes.data(),item.arg1);else ps2::gif::render(int(item.arg0),item.bytes.data(),item.arg1);}
 else {if(vu){ps2::gif::drop_held();ps2::gs::queue::post(item.type,item.arg0,item.arg1,nullptr,0);}else ps2::gif::render_reset();}
 }
}
void flush(){drain(true);drain(false);ps2::gs::queue::who=ps2::gs::queue::Role::Emulation;}
std::vector<std::pair<unsigned,std::uint64_t>> expected(const std::array<std::uint8_t,80>&p){
 std::vector<std::pair<unsigned,std::uint64_t>> r;const auto regs=ps2::load<std::uint64_t>(p.data()+8);
 for(unsigned i=0;i<8;++i){unsigned reg=(regs>>(i*4))&15;r.emplace_back(reg,reg==15?0:ps2::load<std::uint64_t>(p.data()+(i+2)*8));}return r;
}
}
int main(){try{
 at1::native_ui::packet_consumer::consume.store(ps2::gs::consume_native_packet);
 at1::native_ui::packet_consumer::invalidate_claims.store(at1::native_packets::reset);
 for(unsigned mode=0;mode<3;++mode)for(unsigned offset:{0u,8192u})for(unsigned seed=0;seed<16;++seed){
  fresh(mode);auto p=packet(seed);stage(offset,p);ps2::dma_fixture::deliver(2,0x80000000|offset,5);
  const auto native_scan_before_pump=scan_state(ps2::gif::g_scan[3]);
  if(mode==2){
   const auto &scan=ps2::gif::g_scan[3];
   check(!scan.active && scan.loop==1 && scan.nloop==1 && scan.nreg==8 &&
         scan.reg==0 && scan.flg==1 && scan.regs==0xf5353160ull);
   check(ps2::gs::queue::vu_messages.size()==1 && ps2::gs::queue::render_messages.empty());
  }
  // Rewrite source BEFORE queued consumers: they must use their owned original.
  ps2::scratch_revision::written(offset,80);std::memset(ps2::g_spr+offset,0xff,80);flush();
  const auto native_scan_after_pump=scan_state(ps2::gif::g_scan[3]);
  check(ps2::gs::native_draws==1);check(ps2::gs::writes==expected(p));check(!ps2::gif::g_paths[3].active);check(ps2::gif::g_tags[3][1]==1);
  // The original transfer/out owners scan on EE before posting to VU. Match
  // every scanner field both before and after the consumer queues are pumped.
  fresh(mode);ps2::gif::transfer(3,p.data(),5);
  check(scan_state(ps2::gif::g_scan[3])==native_scan_before_pump);
  flush();check(scan_state(ps2::gif::g_scan[3])==native_scan_after_pump);
  check(ps2::gs::native_draws==0);check(ps2::gs::writes==expected(p));
 }
 // Masked PATH3 downgrades metadata, keeps original bytes in the existing Held.
 for(unsigned mode:{0u,1u,2u}){fresh(mode);auto p=packet(99);stage(0,p);ps2::gif::g_held.masked=true;
  ps2::dma_fixture::deliver(2,0x80000000,5);drain(true);check(ps2::gif::g_held.data==std::vector<std::uint8_t>(p.begin(),p.end()));
  check(ps2::gs::native_draws==0);check(ps2::gs::writes.empty());ps2::gif::g_held.masked=false;ps2::gif::release(false);flush();check(ps2::gs::writes==expected(p));check(ps2::gs::native_draws==0);
 }
 // Actual callback refusal and active predecessor paths never lose the packet.
 for(unsigned mode=0;mode<3;++mode)for(unsigned why=0;why<5;++why){fresh(mode);auto p=packet();stage(0,p);
  if(why==0)ps2::gs::reject_gpu=true;
 if(why==1)ps2::gs::trace=true;
 if(why==2)ps2::gif::g_paths[1].active=true;
 if(why==3)ps2::gs::external::on=true;
  ps2::dma_fixture::deliver(2,0x80000000,5);
 if(why==4){if(mode==0)continue;at1::native_packets::reset();}flush();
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
 for(unsigned mode=0;mode<3;++mode){fresh(mode);auto p=packet();stage(0,p);std::memset(ps2::g_spr+80,0,16);
  ps2::dma_fixture::deliver(2,0x80000000,6);flush();check(ps2::gs::native_draws==0);
  ps2::dma_fixture::deliver(2,0x80000000,5);flush();check(ps2::gs::native_draws==0);check(ps2::gs::writes.size()==16);
 }
 // Reset before consumption, token replay, corrupted identity and bounded slots.
 for(unsigned mode:{1u,2u}){fresh(mode);auto p=packet();stage(0,p);ps2::dma_fixture::deliver(2,0x80000000,5);ps2::gif::reset();flush();check(ps2::gs::native_draws==0);}
 fresh(0);auto p=packet();std::vector<Message> messages;
 for(unsigned i=0;i<64;++i){stage(0,p);Message m;check(at1::native_packets::seal(0,p,m));messages.push_back(m);}
 stage(0,p);Message extra;check(!at1::native_packets::seal(0,p,extra));
 ps2::gif::render_native(messages[0]);check(ps2::gs::native_draws==1);ps2::gif::render_native(messages[0]);check(ps2::gs::native_draws==1);
 auto bad=messages[1];bad.packet[24]^=1;ps2::gif::render_native(bad);ps2::gif::render_native(messages[1]);check(ps2::gs::native_draws==1);
 at1::native_packets::reset();ps2::gif::render_native(messages[2]);check(ps2::gs::native_draws==1);
 // Generation ABA, explicit yield/discard, and already loaded live code.
 for(unsigned why=0;why<3;++why){fresh(0);stage(0,p);
 if(why==0)ps2::scratch_revision::written(0,1);
 if(why==1)at1::native_packets::discard_pending();
 if(why==2)ps2::ee::live::loaded=true;
  ps2::dma_fixture::deliver(2,0x80000000,5);check(ps2::gs::native_draws==0);check(ps2::gs::writes==expected(p));}
 std::cout<<"PASS "<<checks<<" checks / "<<cases<<" cases; actual DMA/GIF/callback bodies, owned EE-VU-render transport, no gameplay/GPU claim\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
