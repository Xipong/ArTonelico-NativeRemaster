#include "at1_native_music.hpp"
#include "ps2/native_lossless_game.hpp"
#include "ps2/memory.hpp"
#include <cassert>
#include <cstring>
#include <iostream>
#include <vector>
namespace ps2 { bool g_watch_on=false; alignas(16) std::uint8_t g_ram[kRamSize]{}; std::uint8_t g_spr[kScratchpadSize]{}; }
using namespace ps2;using namespace ps2::at1_native_music;
constexpr uint32_t H=0x1000,T=0x2000,D=0x3000,J=0x4000,SP=0x5000,HEAD=0x6000,L=0x8000,R=0xa000,INPUT=0xc000;
void w(uint32_t p,uint32_t v){std::memcpy(g_ram+p,&v,4);}void be(uint32_t p,uint32_t v){for(int i=0;i<4;++i)g_ram[p+i]=v>>(24-i*8);}
struct Context{bool fail=false,throwing=false;unsigned calls=0;};
bool provide(void*ctx,const ReplacementRequest&r){auto &x=*static_cast<Context*>(ctx);++x.calls;
 assert(r.archive==0&&r.member==17&&r.total_frames==64&&r.sample_rate==48000);
 if(r.phase==ReplacementPhase::Header){assert(r.original_header.size()>=24);return true;}
 for(auto &v:r.left)v=100;for(auto &v:r.right)v=-100;
 if(x.throwing)throw 1;return !x.fail;
}
const char *manifest;
Cpu setup(Context&ctx,unsigned headerBytes=64,unsigned version=4,bool admitted=true,unsigned total=64,unsigned parsedLoop=0,unsigned rawLoop=0){std::memset(g_ram,0,sizeof(g_ram));(void)ctx;assert(ps2::iop::native_music::configure_game_lossless(retail_sha256,manifest));disable_trace();
 w(H+4,T);w(T+4,D);w(T+8,0x7000);w(D+8,J);w(D+120,0x3a1728);w(D+124,T);w(D+128,0x398558);w(D+132,D);w(D+136,999);
 g_ram[D+12]=3;g_ram[D+13]=4;g_ram[D+14]=2;g_ram[D+15]=18;
 w(D+16,32);w(D+20,48000);w(D+24,total);w(D+80,2);w(D+84,18);w(D+88,32);
 w(D+92,L);w(D+96,4096);w(D+100,(R-L)/2);w(D+112,total);w(D+72,INPUT);
 w(D+36,parsedLoop);
 w(J+12,3);w(J+16,2);w(J+20,2);w(J+24,INPUT);w(J+28,2);w(J+32,L);w(J+36,R);
 g_ram[HEAD]=0x80;g_ram[HEAD+3]=headerBytes-4;g_ram[HEAD+4]=3;g_ram[HEAD+5]=18;g_ram[HEAD+6]=4;g_ram[HEAD+7]=2;be(HEAD+8,48000);be(HEAD+12,total);g_ram[HEAD+18]=version;
 if(headerBytes>=(version==3?48u:60u))g_ram[HEAD+(version==3?23:35)]=rawLoop;
 if(headerBytes==40&&version==4)std::memcpy(g_ram+HEAD+34,"(c)CRI",6);
 w(SP,HEAD);w(SP+4,headerBytes);Cpu c{};c.r[29].w[0]=SP;c.r[4].w[0]=H;c.r[5].w[0]=0;c.r[6].w[0]=17;
 replacement_observe(c,0x3aa378);c.r[31].w[0]=0x3aa408;replacement_observe(c,0x3a7968);
 c.r[16].w[0]=H;c.r[17].w[0]=0;c.r[18].w[0]=17;g_ram[H+1]=1;replacement_observe(c,0x3aa4a8);
 c.r[16].w[0]=T;replacement_observe(c,0x3a13d4);
 c.r[16].w[0]=0x7000;c.r[19].w[0]=T;c.r[18].w[0]=D;c.r[17].w[0]=headerBytes;replacement_observe(c,0x3a1608);
 assert(replacement_stats().headers==(admitted?1u:0u));c.r[16].w[0]=D;return c;
}
int main(int argc,char**argv) {
 assert(argc==4);manifest=argv[1];Context context;auto c=setup(context);
 replacement_observe(c,0x399688);assert(replacement_stats().frames==32);
 for(unsigned i=0;i<32;++i){int16_t l,r;std::memcpy(&l,g_ram+L+i*2,2);std::memcpy(&r,g_ram+R+i*2,2);assert(l==1000&&r==-1000);}
 w(D+136,1031);w(T+64,32);w(D+112,32);w(D+104,32);w(J+32,L+64);w(J+36,R+64);
 replacement_observe(c,0x399688);assert(replacement_stats().frames==64);
 for(int i=2;i<4;++i){manifest=argv[i];c=setup(context,64,4,false);replacement_observe(c,0x399688);assert(replacement_stats().frames==0);}
 manifest=argv[1];c=setup(context,40,4,true);replacement_observe(c,0x399688);assert(replacement_stats().frames==32);
 c=setup(context,40,4,false,64,1);{const std::vector<std::uint8_t> before(g_ram,g_ram+kRamSize);replacement_observe(c,0x399688);assert(!replacement_stats().frames&&!std::memcmp(before.data(),g_ram,kRamSize));}
 c=setup(context,64,4,false,64,0,2);replacement_observe(c,0x399688);assert(!replacement_stats().frames);
 manifest=argv[1];c=setup(context);invalidate_replacement_bindings();replacement_observe(c,0x399688);assert(replacement_stats().frames==0);
 assert(!ps2::iop::native_music::configure_game_lossless("wrong",manifest));
 ps2::iop::native_music::disable_game_lossless();assert(!replacement_stats().enabled);
 std::cout<<"manifest/WAV through witnessed game PCM completion, original-counter mapping and reset fallback PASS\n";return 0;
}
