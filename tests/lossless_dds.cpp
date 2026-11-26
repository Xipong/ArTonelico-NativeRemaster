#include "at1_hd_textures.hpp"
#include <cassert>
#include <stdexcept>
using namespace at1::hd;
using Bytes=std::vector<std::uint8_t>;
void put(Bytes& b,unsigned p,unsigned v){for(unsigned i=0;i<4;++i)b.at(p+i)=v>>(8*i);}
Bytes raw(bool dx,bool bg,unsigned w=3,unsigned h=2){
 Bytes b((dx?148:128)+w*h*4);put(b,0,0x20534444);put(b,4,124);put(b,8,0x100f);put(b,12,h);put(b,16,w);put(b,20,w*4);put(b,76,32);put(b,108,0x1000);
 if(dx){put(b,80,4);put(b,84,0x30315844);put(b,128,bg?87:28);put(b,132,3);put(b,140,1);}
 else{put(b,80,0x41);put(b,88,32);put(b,92,bg?0xff0000:255);put(b,96,0xff00);put(b,100,bg?255:0xff0000);put(b,104,0xff000000);}
 for(unsigned i=0;i<w*h;++i)put(b,(dx?148:128)+4*i,0x80112233+i);
 return b;
}
void reject(const Bytes&b){bool failed=false;try{parse_dds(b);}catch(const std::runtime_error&){failed=true;}assert(failed);}
int main(){
 for(bool dx:{false,true})for(bool bg:{false,true}){
  auto b=raw(dx,bg);auto im=parse_dds(b);assert(im.format==(bg?5u:4u)&&im.blocks.size()==6);
  auto omitted=b;put(omitted,8,0xe);put(omitted,108,0);assert(parse_dds(omitted).blocks==im.blocks);
  put(omitted,28,1);assert(parse_dds(omitted).blocks==im.blocks);
  for(unsigned y=0;y<2;++y)for(unsigned x=0;x<3;++x){auto v=0x80112233u+y*3+x;assert(decode_texel(im,x,y)==(bg?((v&0xff00ff00)|((v&255)<<16)|((v>>16)&255)):v));}
  auto bad=b;bad.pop_back();reject(bad);bad=b;bad.push_back(0);reject(bad);
  for(unsigned pitch:{0u,11u,16u}){bad=b;put(bad,20,pitch);reject(bad);}
  bad=b;put(bad,8,0x1007);reject(bad);bad=b;put(bad,8,0x8100f);reject(bad);
  bad=b;put(bad,16,8193);reject(bad);bad=b;put(bad,112,0x200);reject(bad);
  bad=b;put(bad,8,0x2100f);put(bad,28,2);put(bad,108,0x401008);bad.resize(b.size()+4);auto mip=parse_dds(bad);assert(mip.blocks==im.blocks);
  omitted=bad;put(omitted,8,0xe);put(omitted,108,0);assert(parse_dds(omitted).blocks==im.blocks);
  bad.pop_back();reject(bad);
  if(dx){for(auto fmt:{29,91,27,90}){bad=b;put(bad,128,fmt);reject(bad);}bad=b;put(bad,144,2);reject(bad);bad=b;put(bad,140,2);reject(bad);}
  else{bad=b;put(bad,80,0x40);reject(bad);bad=b;put(bad,88,24);reject(bad);bad=b;put(bad,104,0);reject(bad);bad=b;put(bad,96,255);reject(bad);}
 }
 // Existing BC1/2/3 still accepted and decoded with their original raw alpha.
 for(unsigned fmt=1;fmt<=3;++fmt){
  Bytes b(128+(fmt==1?8:16));put(b,0,0x20534444);put(b,4,124);put(b,8,0x1007);put(b,12,4);put(b,16,4);put(b,76,32);put(b,80,4);put(b,84,fmt==1?0x31545844:fmt==2?0x33545844:0x35545844);put(b,108,0x1000);
  auto im=parse_dds(b);assert(im.format==fmt);(void)decode_texel(im,3,3);
  // The same payload and mip layout must dispatch identically through DX10.
  Bytes dx=b;dx.insert(dx.begin()+128,20,0);put(dx,84,0x30315844);put(dx,132,3);put(dx,140,1);
  put(dx,128,fmt==1?71:fmt==2?74:77);auto extended=parse_dds(dx);assert(extended.format==fmt&&extended.blocks==im.blocks);
  put(dx,28,3);dx.resize(148+(fmt==1?8:16)*3);assert(parse_dds(dx).blocks==im.blocks);
  dx.pop_back();reject(dx);
  for(unsigned invalid:{0u,70u,72u,73u,75u,76u,78u,0xffffffffu}){
   auto bad=b;bad.insert(bad.begin()+128,20,0);put(bad,84,0x30315844);put(bad,132,3);put(bad,140,1);put(bad,128,invalid);reject(bad);
  }
  for(unsigned invalid:{0u,0x32545844u,0x34545844u,0xffffffffu}){auto bad=b;put(bad,84,invalid);reject(bad);}
 }
}
