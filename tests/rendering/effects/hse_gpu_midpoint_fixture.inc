#include <cassert>
#include <fstream>
#include "at1_owned_gpu_sprite_translation.hpp"
namespace ps2::gs::gpu {
void fixture_begin(){assert(g_replay_verify);bench_start();assert(g_replay&&g_replay->ready()&&g_bench.capturing);}

void fixture_finish(){
 if(const char*path=std::getenv("AT1_PRIVATE_GPU_CAPTURE")){
  assert(g_bench.subs.size()==1);std::ofstream out(path,std::ios::binary);
  auto word=[&](std::uint32_t v){out.write(reinterpret_cast<const char*>(&v),4);};word(g_bench.subs.size());
  for(const auto&sub:g_bench.subs){word(sub.commands.size());for(const auto&cmd:sub.commands){word(cmd.pipeline);word(cmd.x);word(cmd.y);word(cmd.param);word(cmd.mip);}
   word(sub.params.size());out.write(reinterpret_cast<const char*>(sub.params.data()),sub.params.size()*4);
   word(sub.arena.size());out.write(reinterpret_cast<const char*>(sub.arena.data()),sub.arena.size()*4);
   word(sub.cache_writes.size());for(const auto&w:sub.cache_writes){assert(w.offset<=UINT32_MAX);word(w.offset);word(w.words.size());out.write(reinterpret_cast<const char*>(w.words.data()),w.words.size()*4);}}
  assert(out.good());
 }
 if(!std::getenv("AT1_PRIVATE_GPU_PAIR")){verify_isolated_replay();return;}

 assert(g_bench.capturing&&g_bench.subs.size()==1&&!g_replay_refusal&&g_scale==1);
 g_bench.capturing=false;assert(wait_gpu());
 const std::array<WGPUBuffer,8> live{g_vram,g_tables,nullptr,nullptr,g_clut,g_scratch,g_cache,g_decoded};
 std::array<std::vector<std::uint32_t>,8> before;
 for(unsigned i=0;i<8;++i)if(i!=2&&i!=3){before[i].resize(g_replay->bytes(i)/4);assert(read_replay_buffer(live[i],g_replay->bytes(i),before[i].data()));}
 auto samples=g_bench.subs;auto&sub=samples[0];assert(sub.commands.size()==5&&sub.commands.back().pipeline==kRaster&&!sub.commands.back().mip);
 auto&cmd=sub.commands.back();auto*p=sub.params.data()+cmd.param*64;
 const auto tile_at=p[0],prim_at=p[1];assert(p[9]==~0u&&p[10]==~0u&&p[5]==0&&p[6]==0&&prim_at+13*28==sub.arena.size());
 std::vector<std::uint32_t> prims(sub.arena.begin()+prim_at,sub.arena.end());
 std::ifstream endpoints(std::getenv("AT1_PRIVATE_GPU_PAIR"),std::ios::binary);std::vector<std::uint32_t> left(364),right(364);endpoints.read(reinterpret_cast<char*>(left.data()),1456);endpoints.read(reinterpret_cast<char*>(right.data()),1456);assert(endpoints.good()&&endpoints.peek()==EOF&&left==prims);
 assert(at1::owned_gpu_sprite_translation::interpolate(left,right,50,100,prims));
 std::vector<std::uint32_t> lists;
 const auto built=tiles::build_now(prims.data(),13,[](void*ctx,std::size_t words){auto&v=*static_cast<std::vector<std::uint32_t>*>(ctx);v.resize(words);return v.data();},&lists);
 assert(built.tiles>0&&built.words==lists.size());sub.arena.resize(tile_at);sub.arena.insert(sub.arena.end(),lists.begin(),lists.end());p[1]=sub.arena.size();p[3]=built.tiles;p[4]=tile_at+built.tiles*2+2;sub.arena.insert(sub.arena.end(),prims.begin(),prims.end());
 cmd.x=std::min(built.tiles,1024u);cmd.y=(built.tiles+1023)/1024;
 assert(g_replay->run(samples,[](const Command&c){return pipeline_of(c);})&&wait_gpu());
 for(unsigned i=0;i<8;++i)if(i!=2&&i!=3){std::vector<std::uint32_t> after(before[i].size());assert(read_replay_buffer(live[i],g_replay->bytes(i),after.data())&&after==before[i]);}
 std::vector<std::uint32_t> vram(g_replay->bytes(0)/4);assert(read_replay_buffer(g_replay->working(0),g_replay->bytes(0),vram.data()));
 const char*output=std::getenv("AT1_PRIVATE_GPU_SAMPLE");assert(output);std::ofstream out(output,std::ios::binary);
 for(unsigned y=0;y<448;++y)for(unsigned x=0;x<640;++x){const auto pixel=vram[ps2::gs::address32(4096,10,x,y)/4];out.write(reinterpret_cast<const char*>(&pixel),4);}assert(out.good());out.close();
 std::fprintf(stderr,"isolated midpoint sprite replay: live bindings unchanged; rebuilt %u tiles\n",built.tiles);
 verify_isolated_replay();assert(!g_replay&&!g_bench.capturing&&g_bench.done);
}
}
