#include "at1_model_transport.hpp"
#include "native_model_direct_fixture.hpp"
#include "gs/authored_scene.hpp"
#include "ps2/memory.hpp"
#include "dmac.hpp"
#include "dma_fixture_boundaries.hpp"
#include "gs/gif.hpp"
#include "gs/queue.hpp"
#include <cassert>
#include <cstring>
#include <vector>
#include <stdexcept>
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{};
alignas(64) std::uint8_t g_spr[kScratchpadSize]{};
alignas(64) std::uint8_t g_vu0_code[4096]{},g_vu1_code[16384]{};
alignas(64) std::uint8_t g_vu0_mem[4096]{},g_vu1_mem[16384]{};
std::uint64_t frame_count(){return 4;}
bool g_watch_on=false;void watch_span(unsigned,unsigned,const char*){}
void drain_vu_thread(){throw std::runtime_error("unexpected drain");}
namespace kernel {bool in_handler(){return false;}int current_thread(){return 0;}}
namespace hw {void dmac_raise(unsigned ch){assert(ch==1);}unsigned read32(unsigned){throw std::runtime_error("unexpected hw read");}}
namespace vu {void code_changed(int){throw std::runtime_error("unexpected code upload");}}
namespace gs {void read_image(std::uint8_t*,unsigned){throw std::runtime_error("unexpected GS read");}}
namespace ipu {void dma_started(int){throw std::runtime_error("unexpected IPU");}}
namespace gif {
bool native_ui_transfer_ready(){return true;}
void vif1_idle(){gs::queue::post(gs::queue::kPath3Idle,0,0,nullptr,0);}
void transfer(int,const std::uint8_t*,unsigned){throw std::runtime_error("unexpected PATH3");}
void transfer_native(const at1::native_packets::Message&){throw std::runtime_error("unexpected native");}
void transfer_scene(const at1_scene_provenance::Message&){throw std::runtime_error("unexpected scene");}
void transfer_hse(const std::uint8_t*,unsigned,std::span<const at1_scene_capture::hse_gif::Claim>){throw std::runtime_error("unexpected HSE");}
void transfer_atlas(const atlas_dma::Message&){throw std::runtime_error("unexpected atlas");}
void transfer_q38(const std::uint8_t*,unsigned,const q38_source::Receipt&){throw std::runtime_error("unexpected Q38");}
}
namespace vif {
bool pause_next=true,paused=false;
unsigned ordinal{};
std::vector<gs::native_model_ordered::Packet> packets;
bool native_model_boundary(){return !paused;}
void transfer_words(int unit,const unsigned*,unsigned n){assert(unit==1&&n==2);}
void transfer(int unit,const std::uint8_t*,unsigned n){
 assert(unit==1&&n==1&&ordinal<packets.size());
 const auto &p=packets[ordinal++];gs::queue::post(gs::queue::kGif,p.path,unsigned(p.bytes.size()/16),p.bytes.data(),unsigned(p.bytes.size()));
 if(pause_next){paused=true;pause_next=false;}
}
bool stalled(int unit){assert(unit==1);return paused;}
}
}

using namespace direct_fixture;
using namespace ps2;
int main(){try{
 gs::queue::render().start(1<<16);gs::authored_scene::layout=9;
 const ordered::Tag outer{0x1000,{0x50000000,0x2000,0,0}};
 const std::array<ordered::Tag,5> tags{{outer,{0x1010,{0x70000000,0,0,0}},
  {0x2000,{0x10000001,0,0,0}},{0x2020,{0x10000001,0,0,0}},{0x2040,{0x60000001,0,0,0}}}};
 for(unsigned scenario=0;scenario<5;++scenario){
  dmac::reset();gs::queue::Header h;const std::uint8_t *data;
  while(gs::queue::render().peek(h,data))gs::queue::render().pop(h);
  std::memset(g_ram+0x1000,0,0x1100);for(const auto &t:tags)std::memcpy(g_ram+t.address,t.words.data(),16);
  auto chain=std::make_unique<ordered::Snapshot>();check(chain->capture({g_ram,kRamSize},0x2000),"actual DMA source snapshot");
  auto native=draw();const auto original=packets(native);
  check(ordered::sender.bind(outer,std::move(chain),std::move(native),{4,9},0x3000),"actual DMA source bind");
  vif::packets=original;vif::ordinal=0;vif::paused=false;vif::pause_next=true;
  ordered::Capture capture;std::vector<ordered::Packet> replayed;unsigned accepted=0,begins=0,ends=0;
  const auto replay=[&](const ordered::Packet &p){replayed.push_back(p);};
  const auto stage=[&](const auto &work){check(replayed.empty() && work.vertices==draw().vertices,"DMA handoff bypassed source job");++accepted;return true;};
  const auto drain=[&]{
   while(gs::queue::render().peek(h,data)){
    if(h.type==gs::queue::kNativeModel){ordered::Marker m;check(h.bytes==sizeof m,"DMA marker size");std::memcpy(&m,data,sizeof m);
     begins+=m.kind==ordered::Kind::begin;ends+=m.kind==ordered::Kind::end;
     capture.marker(m,{4,9},true,stage,replay);
    }else if(h.type==gs::queue::kGif){if(!capture.packet(h.arg0,data,h.arg1,h.bytes,replay))replayed.push_back({h.arg0,{data,data+h.bytes}});}
    else {check(h.type==gs::queue::kPath3Idle,"unexpected DMA bus work");capture.cancel(replay);}
    gs::queue::render().pop(h);
   }
  };
  dmac::write(0x10009030,0x1000);dmac::write(0x10009020,0);
  dmac::write(0x10009000,scenario==4 ? 0x105 : 0x145);
  drain();check(vif::paused && replayed.size()==(scenario==4 ? 1u : 0u),"source pause frontier");
  if(scenario==3){dmac::write(0x10009000,0);drain();check(!accepted && !capture.active() && replayed.size()==1 && replayed[0].bytes==original[0].bytes,"CHCR cancel lost original bytes");continue;}
  if(scenario==1)g_ram[0x2024]^=16;
  if(scenario==2)g_ram[0x2030]^=1;
  vif::paused=false;dmac::resume(1);drain();
  check(!capture.active() && !ordered::sender.active() && replayed.size()==3,"DMA completion did not close source owner");
  check(accepted==(scenario==0 ? 1u : 0u),"DMA accepted changed source");
  check(begins==(scenario==4 ? 0u : 1u) && ends==(scenario==0 ? 1u : 0u),"DMA source marker order");
  auto expected=original;
  if(!scenario)for(unsigned i=0;i<6;++i)expected[1].bytes[16*(6+3*i)+13]|=128;
  for(unsigned i=0;i<3;++i)check(replayed[i].path==expected[i].path && replayed[i].bytes==expected[i].bytes,"DMA replay order/bytes changed");
 }
 std::cout<<"production channel1 CALL: source order, pause/resume, CHCR stop, mutated tag/payload and TTE refusal OK\n";
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
