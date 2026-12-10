#pragma once
#include <cstdint>
#include <span>
#include <vector>

// The standalone probes use checked byte vectors. Desktop and keyboard
// witnesses initialize the same layouts with the production EE store helpers.
inline void selector_sprites(unsigned T, auto w16, auto w32) {
 constexpr unsigned sprites[]{0x412270,0x4122c0,0x412220};
 for(unsigned i=0;i<3;++i) {w32(T+i*48,sprites[i]);w16(T+i*48+12,25);
  w32(T+i*48+16,190);w32(T+i*48+20,i==2?23:25);}
 w32(T+144,0x411100);w16(T+148,10);w16(T+150,2);w16(T+156,15);
}

namespace mf {
constexpr unsigned N=0x1800000,DS=N-96,IS=N-16,T=0x417c30;
constexpr unsigned titles[]{0xa293e0,0xa79428,0xa79430,0xa79438,0xa293f0,0xa79440,0xa79448,
 0xa29400,0xa79450,0xa79458,0xa29410,0xa29420,0xa29430,0xa79460};
void build(std::span<std::uint8_t> ram, auto w16, auto w32, int mode, bool craft=true, bool extra=true) {
 ram[0xd06070]=craft?1:0;
 std::vector<int> ids;
 if(mode==0) ids={4,5,6,8,9,7,10,11};
 else {if(mode==1) ids.push_back(17);if(craft) ids.push_back(14);if(extra) ids.push_back(15);
       for(int id:{16,12,13}) ids.push_back(id);}
 w32(N,T);w32(N+4,34);w32(N+8,50);w32(N+12,ids.size());w32(N+16,1);w32(N+24,N+1120);
 w16(N+1052,ids.size());w16(N+1054,1);w16(N+1064,0x700);w32(N+1116,ids.size());
 ram[N+1070]=128;w32(N+1076,0x3f800000);
 w16(DS+4,190);w16(DS+6,25);w32(DS+88,0x2bf688);w32(IS,0x2bf5b0);
 for(unsigned i=0;i<14;++i) w32(0x890b40+(i+4)*8-32,titles[i]);
 for(unsigned i=0;i<ids.size();++i) {
  unsigned a=N+1120+i*8;w16(a,3);w16(a+2,3);w32(a+4,titles[ids[i]-4]);
  w16(N+1080+i*2,ids[i]);ram[N+28+i]=3;
 }
 selector_sprites(T, w16, w32);
}
}

namespace ef {
constexpr unsigned D=0x1200000,M=D+0x53f0,T=0x73b2e0;
void build(std::span<std::uint8_t> ram, auto w16, auto w32, unsigned SP) {
 w16(D+0x330,1);ram[D+1110]=1;
 w32(M,T);w32(M+4,100);w32(M+8,240);w32(M+12,3);w32(M+16,4);w32(M+24,D+0x5828);
 w16(M+1052,3);w16(M+1054,1);w16(M+1064,0x700);
 ram[M+1070]=128;w32(M+1076,0x3f800000);
 w16(SP,0);w16(SP+2,0);w16(SP+4,190);w16(SP+6,25);
 for(unsigned i=0;i<3;++i) {
  unsigned source=D+0x10000+i*32;w32(D+16+i*4,source);w16(source,0x4081);
  unsigned a=D+0x5828+i*32;w16(a,3);w16(a+2,3);w32(a+4,source);
  for(unsigned k=1;k<=3;++k) {w16(a+k*8,k-1);w16(a+k*8+2,1);w32(a+k*8+4,190);}
  w16(D+0x5aa8+i*2,i);ram[M+28+i]=3;
 }
 selector_sprites(T, w16, w32);
}
}
