#include "at1_model_transport.hpp"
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
bool g_watch_on=false;void watch_span(unsigned,unsigned,const char*){}
void drain_vu_thread(){throw std::runtime_error("unexpected drain");}
namespace ee::live {bool has_loaded_libraries(){return false;}}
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
void transfer_words(int unit,const unsigned*,unsigned n){assert(unit==1&&n==2);}
void transfer(int unit,const std::uint8_t*,unsigned n){assert(unit==1&&n==1);if(pause_next){paused=true;pause_next=false;}}
bool stalled(int unit){assert(unit==1);return paused;}
}
}
using namespace at1::model_transport;
using namespace ps2;
std::vector<gs::queue::Type> drain(){std::vector<gs::queue::Type> v;gs::queue::Header h;const std::uint8_t*p;while(gs::queue::render().peek(h,p)){v.push_back(static_cast<gs::queue::Type>(h.type));if(h.type==gs::queue::kModelOwnership){Marker m;std::memcpy(&m,p,sizeof m);if(m.kind==Kind::cancel)v.push_back(gs::queue::kReset);}gs::queue::render().pop(h);}return v;}
int main(){
 gs::queue::render().start(4096);
 std::array<Tag,3> tags{{{0x1000,{0x10000001,0,0,0}},{0x1020,{0x10000001,0,0,0}},{0x1040,{0x70000000,0,0,0}}}};
 for(unsigned scenario=0;scenario<4;++scenario){
  dmac::reset();drain();std::memset(g_ram+0x1000,0,0x50);for(auto&t:tags)std::memcpy(g_ram+t.address,t.words.data(),16);
  vif::paused=false;vif::pause_next=true;
  Snapshot snapshot;assert(snapshot.capture(std::span<const std::uint8_t>(g_ram,kRamSize),0x1000));
  assert(sender.prepare({0,9,0x2000,1,0x3000,0x1000},snapshot,true));
  dmac::write(0x10009030,0x1000);dmac::write(0x10009020,0);dmac::write(0x10009000,0x145);
  assert(sender.running()&&vif::paused);assert(drain()==std::vector<gs::queue::Type>{gs::queue::kModelOwnership});
  if(scenario==2){dmac::write(0x10009000,0);assert(!sender.pending());assert(drain()==(std::vector<gs::queue::Type>{gs::queue::kModelOwnership,gs::queue::kReset}));continue;}
  if(scenario==3)g_ram[0x1030]^=1; // referenced payload mutated, all tags unchanged
  if(scenario==1)g_ram[0x1024]=0x10; // foreign/mutated job after pause
  vif::paused=false;dmac::resume(1);assert(!sender.pending());auto messages=drain();
  if(scenario==0)assert(messages==(std::vector<gs::queue::Type>{gs::queue::kPath3Idle,gs::queue::kModelOwnership}));
  else assert(messages==(std::vector<gs::queue::Type>{gs::queue::kModelOwnership,gs::queue::kReset,gs::queue::kPath3Idle}));
 }
}
