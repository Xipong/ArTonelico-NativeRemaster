#include "at1_model_resource_hooks.hpp"
#include <cassert>
#include <fstream>
#include <vector>
#include <iostream>
using at1::model_resource_hooks::Session;
using at1::model_resource_hooks::Registers;
std::vector<std::uint8_t> file(const char*name){std::ifstream f(name,std::ios::binary);assert(f);return {std::istreambuf_iterator<char>(f),{}};}
int main(int argc,char**argv){
 ps2::Cpu c{};c.pc=123;c.budget=-5;c.r[4].d[0]=UINT64_MAX;c.r[29].w[0]=UINT32_MAX;const auto before=c;
 using namespace ps2::at1_model_resource_hooks;
 root_begin(c);init_begin(c);reset_begin(c);loaded(c);ready(c);init_complete(c);retire(c);freed(c);shop_retire(c);root_end(c);
 assert(!std::memcmp(&before,&c,sizeof c));assert(!session.lookup(1));assert(!session.constructing());assert(!session.configure({},true));
 if(argc==1)return 0;assert(argc==6);
 auto elf=file(argv[1]);assert(elf.size()==9974324);std::array<std::vector<std::uint8_t>,4> models;for(unsigned i=0;i<4;++i){models[i]=file(argv[i+2]);assert(models[i].size()==17456);}
 constexpr unsigned O=0x1300000,B=O+70880,P=O+70768,S=O-256;
 for(unsigned fault=0;fault<22;++fault){
  std::vector<std::uint8_t> ram(32u<<20);std::copy(elf.begin()+0x1000,elf.end(),ram.begin()+0x100000);
  auto put=[&](unsigned a,unsigned v){std::memcpy(ram.data()+a,&v,4);};Session h;
  assert(h.configure(ram,true));h.root_begin({O+73584});
  put(O,0xffff0000);put(O+8,O);put(O+12,0x2dbaf0);put(O+16,0x2dbb7c);put(O+20,0x2dbba0);put(O+24,0x2dbba8);put(O-16,0x2dd4f8);
  if(fault==1)put(O+12,0);if(fault==2)put(O+28,17);if(fault==3)put(O-16,0);
  h.init_begin({O-32,0x13cc04,O});
  for(unsigned i=0;i<4;++i){
   const auto object=B+608*i,base=0x1600000+65536*i;
   std::copy(models[i].begin(),models[i].end(),ram.begin()+base);
   put(S,i);put(S+8,B);put(S+16,12);put(S+24,0x8bc048);put(S+32,0x320334);put(S+48,P);put(S+56,B);put(S+88,0x31d704);put(S+96,P);put(S+104,O);put(S+160,0x31d634);put(S+176,0x2dbb1c);put(S+208,0x13cc04);put(S+240,0x2dd4f8);
   if(fault==4)put(S+88,0);if(fault==5)put(S+176,0);if(fault==6)put(S+24,0);if(fault==7)put(S,4);
   Registers reset{S,0x14f468,object};if(fault==8)reset.ra=0;if(fault==9)reset.sp+=16;h.reset_begin(reset);assert(!h.constructing());if(fault==10)h.reset_begin(reset);
   put(S-48,17456);put(S-16,0x14f474);
   Registers load{S-48,0x14f0d4,0,base,object};if(fault==11)load.ra=0;if(fault==12)load.s1+=608;if(fault==13)load.v0+=16;if(fault==14)put(S-48,17455);if(fault==15)h.freed({0,0,base});h.loaded(load);
   const auto pending=h.constructing();assert(pending.has_value()==(fault==0||fault>=16));
   if(pending){assert(pending->token.object==object&&pending->base==base&&pending->size==17456&&pending->token.generation);
    auto retired=h;retired.retire({0,0,object});assert(!retired.constructing());
    auto freed=h;freed.freed({0,0,0x1000});assert(!freed.constructing());
    auto ended=h;ended.root_end({});assert(!ended.constructing());
    ram[0x14f43c]^=1;assert(!h.constructing());ram[0x14f43c]^=1;
   }
   put(object,base+112);put(object+76,base);put(object+88,1);put(object+596,1);
   Registers done{S,0,0,0,0,object};if(fault==16)done.sp+=16;if(fault==17)done.s3+=608;if(fault==18)put(object+88,5);h.ready(done);assert(!h.constructing());
  }
  h.init_complete({O-64,0,0,0,O});assert(!h.constructing());
  if(fault==19)h.shop_retire({0,0,O});if(fault==20)h.root_end({});if(fault==21)ram[0x14f43c]^=1;
  for(unsigned i=0;i<4;++i)assert(h.lookup(B+608*i).has_value()==(fault==0));
  if(!fault){h.retire({0,0,B});assert(!h.lookup(B));h.freed({0,0,0x1610000});assert(!h.lookup(B+608));h.root_end({});assert(!h.lookup(B+1216));}
 }
 std::cout<<"controlled source-hook lifecycle: positive +21negative cases PASS; no live scene claim\n";
}

