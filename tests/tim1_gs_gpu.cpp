#include <webgpu/wgpu.h>
#include "gs/gs.hpp"
#include "gs/gpu/gpu.hpp"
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
int main(int argc,char**argv){assert(argc==2);std::cout<<"wgpu-native version="<<wgpuGetVersion()<<"\n";ps2::gs::init();assert(ps2::gs::gpu::mode()==ps2::gs::gpu::Mode::primary);std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(f),{}};
 at1::tim1_owned::Texture t;assert(at1::tim1_owned::prepare_b01(bytes,t));std::vector<std::uint8_t> image,palette;
 assert(at1::tim1_owned::image_transfer(t,0,image));assert(at1::tim1_owned::palette_transfer(t,512,palette));
 for(unsigned chunk:{1u,7u,4096u}){std::vector<std::uint32_t> vram(ps2::gs::kMemorySize/4,0xa5a5a5a5u),clut(512);ps2::gs::gpu::write_state(vram,1,clut);Path path{};Sink sink;
  for(const auto*stream:{&image,&palette})for(unsigned q=0;q<stream->size()/16;){auto count=std::min(chunk,unsigned(stream->size()/16-q));walk(path,stream->data()+q*16,count,sink);q+=count;}assert(!path.active);ps2::gs::gpu::download(ps2::gs::memory());
  for(unsigned y=0;y<256;++y)for(unsigned x=0;x<256;++x)assert(ps2::gs::read_pixel(19,0,4,x,y)==t.indices[y*256+x]);
  for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x)assert(ps2::gs::read_pixel(2,512,1,x,y)==t.gs_palette[y*16+x]);
  for(unsigned n=0;n<ps2::gs::kMemorySize;++n)if(n>=65536&&(n<131072||n>=139264))assert(ps2::gs::memory()[n]==0xa5);
 }

 // Explicit test-only sampler state, not a reconstruction of the game's scene.
 using ps2::gs::write;
 write(0x1a,1);write(0x4c,32ull|(4ull<<16));write(0x4e,1ull<<32);
 write(0x40,(255ull<<16)|(255ull<<48));write(0x18,0);write(0x47,0);

 const auto tex0=[](unsigned cbp){return (4ull<<14)|(19ull<<20)|(8ull<<26)|(8ull<<30)|(1ull<<34)|(1ull<<35)|(std::uint64_t(cbp)<<37)|(2ull<<51)|(1ull<<61);};
 const auto draw=[&]{write(0x00,6|16|256);write(0x01,0x80808080);write(0x03,0);write(0x05,0);write(0x03,4096ull|(4096ull<<16));write(0x05,4096ull|(4096ull<<16));ps2::gs::gpu::download(ps2::gs::memory());};
 const auto compare=[&](unsigned alpha,bool zero_palette=false){
  unsigned different_from_baseline=0;
  for(unsigned y=0;y<256;++y)for(unsigned x=0;x<256;++x){
   const unsigned original=t.palette[t.indices[y*256+x]],c=zero_palette?0:original;
   const unsigned a=((c&0x7fff)||(c&0x8000))?alpha:0;
   const unsigned expected=((c&31)<<3)|(((c>>5)&31)<<11)|(((c>>10)&31)<<19)|(a<<24);
   assert(ps2::gs::read_pixel(0,1024,4,x,y)==expected);
   if(((original&0x7fff)||(original&0x8000))&&(alpha!=128||zero_palette))++different_from_baseline;
  }
  return different_from_baseline;
 };
 write(0x3b,128ull|(1ull<<15)|(128ull<<32));write(0x06,tex0(512));draw();compare(128);
 // Negative-state control: TEXA change must reach the compute sampler, not a
 // stale decoded texture. Restoring it must recover the exact baseline.
 write(0x3b,64ull|(1ull<<15)|(64ull<<32));draw();assert(compare(64)>0);
 write(0x3b,128ull|(1ull<<15)|(128ull<<32));draw();compare(128);
 // Separate zero CLUT, nonoverlapping with both atlases and framebuffer.
 auto zero=t;zero.gs_palette.fill(0);std::vector<std::uint8_t> zero_upload;
 assert(at1::tim1_owned::palette_transfer(zero,768,zero_upload));Path path{};Sink sink;
 walk(path,zero_upload.data(),unsigned(zero_upload.size()/16),sink);assert(!path.active);
 write(0x06,tex0(768));draw();assert(compare(128,true)>0);
 write(0x06,tex0(512));draw();compare(128);
 // Disabled transfer cannot overwrite an indexed texel.
 const std::vector<std::uint8_t> before_disabled(ps2::gs::memory(),ps2::gs::memory()+ps2::gs::kMemorySize);
 write(0x53,3);std::uint8_t poison[16];std::memset(poison,0xff,sizeof poison);ps2::gs::write_image(poison,1);ps2::gs::gpu::download(ps2::gs::memory());
 assert(std::equal(before_disabled.begin(),before_disabled.end(),ps2::gs::memory()));
 std::cout<<"PASS actual compute upload/CLUT/raster/readback, TEXA/CLUT negative controls and recovery, disabled transfer\n";
}
