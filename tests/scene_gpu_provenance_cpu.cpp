#include "at1_scene_provenance.hpp"
#include <cassert>
#include <iostream>
#include <vector>
namespace p=ps2::at1_scene_provenance;
struct Command {unsigned pipeline,x,y,param;};
int main(int argc,char **argv){
 assert(argc==2);
 p::configure(true);p::Claim first{},second{};first.identity={1,100,3,0x1a00000,0x1800000,7};first.offset=256;second=first;second.identity.actor_slot=4;second.offset=512;
 std::vector<unsigned> arena(80,0x12345678),shapes(56);shapes[0]=0;shapes[1]=1;shapes[28]=1;shapes[29]=1;
 std::vector<std::array<unsigned,64>> params(1);params[0][1]=80;params[0][2]=0;params[0][3]=4;
 std::vector<Command> commands{{17,4,1,0}};const auto raster=[](const Command &c){return c.pipeline==17;};
 const auto capture=[&](unsigned owner){p::gpu_capture(owner,commands,params,std::span<const unsigned>(arena),std::span<const unsigned>(shapes),raster);};
 {p::Scope scope(&first,1);p::active.observed=1;p::gpu_shape(9,0,1);}
 {p::Scope scope(&second,2);p::active.observed=1;p::gpu_shape(9,28,1);
  // Flush an earlier batch while another source owns the current draw scope.
  p::gpu_batch(9,0,2,0,0);
 }
 auto saved_arena=arena,saved_shapes=shapes;auto saved_params=params;auto saved_commands=commands;
 capture(9);assert(p::gpu_receipt_count==2&&p::gpu_receipts[0].source.identity.actor_slot==3&&p::gpu_receipts[1].source.identity.actor_slot==4);
 assert(p::gpu_receipts[0].source.shape==0&&p::gpu_receipts[1].source.shape==28&&p::gpu_receipts[1].setup[0]==0x12345678);
 assert(arena==saved_arena&&shapes==saved_shapes&&params==saved_params&&!std::memcmp(commands.data(),saved_commands.data(),commands.size()*sizeof(Command)));
 std::vector<p::GpuReceipt> replay_mapping;p::gpu_snapshot(9,replay_mapping);assert(replay_mapping.size()==2&&replay_mapping[1].source.shape==28);
 auto owned=p::gpu_receipts[0];arena[0]=0;shapes[1]=99;assert(p::gpu_receipts[0].setup==owned.setup&&p::gpu_receipts[0].shape==owned.shape&&replay_mapping[0].shape==owned.shape);arena=saved_arena;shapes=saved_shapes;
 capture(9);assert(p::gpu_receipt_count==2); // take-once
 for(unsigned fault=0;fault<9;++fault){unsigned owner=10+fault;
  {p::Scope scope(&first,10+fault);p::active.observed=1;p::gpu_shape(owner,0,1);}
  p::gpu_batch(owner,0,2,0,0);const auto before=p::gpu_receipt_count;
  if(fault==0)params[0][1]=79; // wrong final arena relocation
  if(fault==1)shapes[0]=~0u; // setup overflow
  if(fault==2)commands[0].x=0;
  if(fault==3)commands[0].pipeline=18;
  if(fault==4)commands[0].param=1;
  if(fault==5)params[0][3]=0;
  if(fault==6)shapes[1]=2;
  if(fault==7)p::gpu_batch(owner,0,2,0,0); // repeated batch binding
  if(fault==8){p::Scope scope(&second,50);p::active.observed=1;p::gpu_shape(owner,0,1);} // shape-offset reuse
  capture(owner);assert(p::gpu_receipt_count==before);
  arena=saved_arena;shapes=saved_shapes;params=saved_params;commands=saved_commands;
 }
 // A third registration cannot resurrect either side of an ambiguous source.
 {p::Scope scope(&first,60);p::active.observed=1;p::gpu_shape(80,0,1);p::gpu_shape(80,28,1);p::gpu_shape(80,0,1);}
 p::gpu_batch(80,0,2,0,0);capture(80);assert(p::gpu_receipt_count==2);
 // Unbound, wrong submission and source retirement cannot invent a match.
 {p::Scope scope(&first,1);p::active.observed=1;p::gpu_shape(90,0,1);}capture(91);capture(90);assert(p::gpu_receipt_count==2);
 {p::Scope scope(&first,1);p::active.observed=1;p::gpu_shape(92,0,1);}p::gpu_batch(92,0,2,0,0);p::next_serial=100;p::invalidate();capture(92);assert(p::gpu_receipt_count==2);
 // Wrong submission cannot confer completion; stale sources remain unproven.
 p::gpu_completed(1234);assert(!p::gpu_receipts[0].queue_completed);
 p::gpu_completed(9);assert(!p::gpu_receipts[0].queue_completed);
 p::minimum_serial.store(1); // controlled fresh epoch for this fixture only
 p::gpu_completed(0);assert(!p::gpu_receipts[0].queue_completed);
 p::gpu_completed(9);assert(p::gpu_receipts[0].queue_completed&&p::gpu_receipts[1].queue_completed);
 assert(!replay_mapping[0].queue_completed); // previous owned snapshot immutable
 p::gpu_snapshot(9,replay_mapping);assert(replay_mapping[0].queue_completed);
 auto *report=std::fopen(argv[1],"wb");assert(report);std::fputs("{\"format\":1",report);p::write_report(report);std::fputs("}",report);assert(!std::fclose(report));
 std::cout<<"PASS immutable source-to-final raster command mapping, relocation/setup bounds, prior-batch flush, take-once, ambiguity and epoch refusal; NOT GPU completion/interpolation\n";
}
