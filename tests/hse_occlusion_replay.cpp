#include "gs/gs.hpp"
#include "gs/gpu/gpu.hpp"
#include "at1_native_packets.hpp"
#include <cassert>
#include <cstring>
#include <algorithm>
#include <fstream>
#include <iostream>
namespace ps2::gs::gpu {void fixture_begin();void fixture_finish();}
using ps2::Reg128;
#include "gif_walk.inc"
struct Sink{
 unsigned sprites=0;
 void tag(const Path&p,const Reg128&q){ps2::gs::g_state.q=1.0f;if(((q.d[0]>>46)&1u)&&p.flg==0){ps2::gs::write(0,(q.d[0]>>47)&0x7ffu);if(((q.d[0]>>47)&7)==6)++sprites;}}
 void reglist(unsigned r,std::uint64_t v){ps2::gs::write(r,v);}static bool runs(std::uint64_t,unsigned){return false;}
 void packed(unsigned r,const Reg128&q){ps2::gs::write_packed(r,q);}void packed_run(const std::uint8_t*,unsigned,std::uint64_t,unsigned,unsigned){throw std::runtime_error("unexpected run");}
 void image(const std::uint8_t*b,unsigned n){ps2::gs::write_image(b,n);}
};
static void rectangle(unsigned x0,unsigned y0,unsigned x1,unsigned y1,std::uint32_t color){
 using ps2::gs::write;write(0,6);write(1,color);
 auto xy=[](unsigned x,unsigned y){return std::uint64_t((x+1728)*16)|(std::uint64_t((y+1824)*16)<<16);};
 write(5,xy(x0,y0));write(5,xy(x1,y1));
}
int main(int argc,char**argv){assert(argc==3);ps2::gs::init();
#ifdef HSE_GPU
 assert(ps2::gs::gpu::mode()==ps2::gs::gpu::Mode::primary);std::vector<std::uint32_t> memory(ps2::gs::kMemorySize/4),clut(512);ps2::gs::gpu::write_state(memory,1,clut);
#endif
 using ps2::gs::write;write(0x1a,1);write(0x4c,128ull|(10ull<<16));write(0x4e,1ull<<32);write(0x40,(639ull<<16)|(447ull<<48));write(0x18,1728ull*16|((1824ull*16)<<32));write(0x47,0);write(0x3b,128ull|(1ull<<15)|(128ull<<32));write(0x42,0x44ull|(128ull<<32));
 // Controlled background is already resident before the owned actor capture.
 rectangle(0,0,640,448,0x80403020);
#ifdef HSE_GPU
 ps2::gs::gpu::download(ps2::gs::memory());
#endif
 std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(f),{}};assert(bytes.size()<1<<20&&bytes.size()%16==0);

#ifdef HSE_GPU
 ps2::gs::gpu::fixture_begin();
#endif
 Path path{};Sink sink;walk(path,bytes.data(),unsigned(bytes.size()/16),sink);assert(!path.active&&sink.sprites>0&&sink.sprites<=64);
#ifdef HSE_GPU
 ps2::gs::gpu::download(ps2::gs::memory());
#endif
 if(const char* path=std::getenv("AT1_PRIVATE_BEFORE_FOREGROUND")){
  std::ofstream out(path,std::ios::binary);
  for(unsigned y=160;y<360;++y)for(unsigned x=316;x<326;++x){
   const auto pixel=ps2::gs::read_pixel(0,4096,10,x,y);out.write(reinterpret_cast<const char*>(&pixel),4);
  }assert(out.good());
 }
 // Controlled opaque foreground crosses the real sprite and must remain in front.
 rectangle(316,160,326,360,0x80d040c0);
#ifdef HSE_GPU
 ps2::gs::gpu::download(ps2::gs::memory());
 ps2::gs::gpu::fixture_finish();
#endif
 std::vector<std::uint32_t> rgba(640*448);unsigned nonzero=0;for(unsigned y=0;y<448;++y)for(unsigned x=0;x<640;++x){auto p=ps2::gs::read_pixel(0,4096,10,x,y);rgba[y*640+x]=p;nonzero+=p!=0;}
 assert(nonzero>1000);std::ofstream out(argv[2],std::ios::binary);out.write(reinterpret_cast<const char*>(rgba.data()),rgba.size()*4);assert(out.good());std::cout<<"source HSE sprites="<<sink.sprites<<" nonzero="<<nonzero<<"\n";
}
