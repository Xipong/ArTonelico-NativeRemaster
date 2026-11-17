#include "gs/gs.hpp"
#include "at1_native_packets.hpp"
#include "at1_tim1_owned.hpp"
#include <cassert>
#include <cstring>
#include <algorithm>
#include <fstream>
#include <iostream>
using ps2::Reg128;
#include "gif_walk.inc"
struct Sink{
 void tag(const Path&,const Reg128&){}
 void reglist(unsigned r,std::uint64_t v){ps2::gs::write(r,v);}
 static bool runs(std::uint64_t,unsigned){return false;}
 void packed(unsigned r,const Reg128&q){ps2::gs::write_packed(r,q);}
 void packed_run(const std::uint8_t*,unsigned,std::uint64_t,unsigned,unsigned){throw std::runtime_error("unexpected packed run");}
 void image(const std::uint8_t*b,unsigned n){ps2::gs::write_image(b,n);}
};
int main(int argc,char**argv){assert(argc==2);ps2::gs::init();std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(f),{}};
 at1::tim1_owned::Texture t;assert(at1::tim1_owned::prepare_b01(bytes,t));std::vector<std::uint8_t> image,palette;
 assert(at1::tim1_owned::image_transfer(t,0,image));assert(at1::tim1_owned::palette_transfer(t,512,palette));
 for(unsigned chunk:{1u,7u,4096u}){std::memset(ps2::gs::memory(),0xa5,ps2::gs::kMemorySize);Path path{};Sink sink;
  for(const auto*stream:{&image,&palette})for(unsigned q=0;q<stream->size()/16;){auto count=std::min(chunk,unsigned(stream->size()/16-q));walk(path,stream->data()+q*16,count,sink);q+=count;}assert(!path.active);
  for(unsigned y=0;y<256;++y)for(unsigned x=0;x<256;++x)assert(ps2::gs::read_pixel(19,0,4,x,y)==t.indices[y*256+x]);
  for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x)assert(ps2::gs::read_pixel(2,512,1,x,y)==t.gs_palette[y*16+x]);
  for(unsigned n=0;n<ps2::gs::kMemorySize;++n)if(n>=65536&&(n<131072||n>=139264))assert(ps2::gs::memory()[n]==0xa5);
 }

 // Explicit test-only sampler state, not a reconstruction of the game's scene.
 using ps2::gs::write;
 write(0x1a,1);write(0x4c,32ull|(4ull<<16));write(0x4e,1ull<<32);
 write(0x40,(255ull<<16)|(255ull<<48));write(0x18,0);write(0x47,0);
 write(0x3b,128ull|(1ull<<15)|(128ull<<32));
 write(0x06,(4ull<<14)|(19ull<<20)|(8ull<<26)|(8ull<<30)|(1ull<<34)|(1ull<<35)|(512ull<<37)|(2ull<<51)|(1ull<<61));
 write(0x00,6|16|256);write(0x01,0x80808080);write(0x03,0);write(0x05,0);
 write(0x03,4096ull|(4096ull<<16));write(0x05,4096ull|(4096ull<<16));
 for(unsigned y=0;y<256;++y)for(unsigned x=0;x<256;++x){auto c=t.palette[t.indices[y*256+x]];unsigned a=(c&0x7fff)||c&0x8000?128:0;unsigned expected=((c&31)<<3)|(((c>>5)&31)<<11)|(((c>>10)&31)<<19)|(a<<24);auto got=ps2::gs::read_pixel(0,1024,4,x,y);if(got!=expected){std::cerr<<"pixel "<<x<<","<<y<<" got="<<std::hex<<got<<" expected="<<expected<<"\n";return 2;}}
 std::cout<<"actual GIF walk/GS transfer all texels and CLUT PASS\n";
}
