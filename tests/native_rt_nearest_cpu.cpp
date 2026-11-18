#include "gs/gpu/rt_nearest_compat.hpp"
namespace native_rt_nearest = ps2::gs::compat::rt_nearest;
#include "native_ui_memory.inc"
#include <fstream>
#include <filesystem>
#include <cassert>
#include <iostream>
#include <random>
int main(int argc,char **argv){assert(argc==2);std::filesystem::path out(argv[1]);std::mt19937 rng(17);unsigned accepted=0,rejected=0;using namespace native_rt_nearest;
 for(unsigned t=0;t<100000;++t){int a=int(rng()%65536)-32768,b=int(rng()%65536)-32768;unsigned u=rng()%16384,v=rng()%16384,s=2+rng()%5;int lo=rng()%2000,hi=lo+rng()%(2048-lo);Axis out{99,99,99,99};
  if(!axis(a,b,u,v,lo,hi,s,out)){++rejected;assert(out.base==99);continue;}++accepted;
  for(int x:{lo,hi})for(unsigned k=0;k<s;++k){std::int64_t D=32ll*(b-a),N=2ll*s*(b-a)*u+(std::int64_t(v)-u)*(32ll*s*x+32ll*k+16ll*(1-int(s))-2ll*s*a);if(D<0){N=-N;D=-D;}auto expected=N/D-(N%D<0);
   auto n=out.base+out.pixel*(x-lo)+out.sample*int(k);auto got=n/out.denominator-(n%out.denominator<0);assert(got==expected);}
 }
 ps2::gs::build_tables();std::vector<unsigned> tables;ps2::gs::swizzle_tables(tables);
 auto write=[&](const char *name,const auto &values){std::ofstream f(out/name,std::ios::binary);f.write(reinterpret_cast<const char*>(values.data()),values.size()*sizeof(values[0]));};
 write("tables.bin",tables);std::vector<unsigned> addresses;
 for(unsigned y=0;y<32;++y)for(unsigned x=0;x<64;++x) addresses.push_back(ps2::gs::address32(0,1,x,y)/4);
 write("addresses.bin",addresses);std::vector<std::int32_t> coeff(24,0);
 for(unsigned scale=2;scale<=6;++scale){Axis a;assert(axis(0,256,8,136,0,15,scale,a));
  assert(source_inside(a,15,scale,64,0,8));assert(!source_inside(a,15,scale,64,0,7));
  coeff[(scale-1)*4]=a.base;coeff[(scale-1)*4+1]=a.pixel;coeff[(scale-1)*4+2]=a.sample;coeff[(scale-1)*4+3]=a.denominator;
 }
 write("coeff.bin",coeff);
 std::cout<<accepted<<" admitted "<<rejected<<" refused\n";
}
