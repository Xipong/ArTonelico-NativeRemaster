#include "at1_audio_codec.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <random>
#include <vector>
namespace ps2 { alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};bool g_watch_on=false; }
namespace baseline {using namespace ps2;
#include "audio_codec_adapter_reference.inc"
}
namespace changed {using namespace ps2;
// This differential uses stock ADX, with no strict replacement owner. The
// native music replacement fixture exercises stream selection and ownership.
struct ReplacementBinding {};
ReplacementBinding *strict_adx_owner(const Cpu &) { return nullptr; }
void reject(ReplacementBinding &, const char *) { std::abort(); }
void record_native_adx(ReplacementBinding *owner, bool) { assert(!owner); }
#include "at1_audio_adx.inc"
}
#include "audio_codec_code_fixture.inc"
int main(){
 using namespace ps2;init_code();std::mt19937 random(833);unsigned cases=0;
 std::vector<std::uint8_t>before(kRamSize),expected(kRamSize);
 const unsigned input=0x1800000,left=0x1801000,right=0x1802000,stack=0x1803000,seed=0x1804000;
 auto put=[&](unsigned p,auto v){std::memcpy(g_ram+p,&v,sizeof v);};
 for(bool stereo:{false,true})for(unsigned i=0;i<100;++i){
  Cpu c;auto*p=reinterpret_cast<std::uint8_t*>(&c);for(unsigned n=0;n<sizeof c;++n)p[n]=random();
  for(unsigned n=0;n<36;++n){g_ram[input+n]=random();}
  g_ram[input]&=0x7f;g_ram[input+18]&=0x7f;
  put(seed,std::uint16_t(random()));
  if(!stereo){c.r[13].d[0]=input;c.r[6].d[0]=left;c.r[18].d[0]=seed;c.r[30].sd[0]=-256;c.r[23].d[0]=0xa70000;for(unsigned r:{5u,14u,16u,17u,21u,22u})c.r[r].sd[0]=std::int16_t(random());std::uint16_t h;std::memcpy(&h,g_ram+input,2);c.r[3].d[0]=h;c.budget=808;}
  else {c.r[15].d[0]=input;c.r[25].d[0]=left;c.r[8].d[0]=right;c.r[29].d[0]=stack;for(unsigned r:{10u,13u,14u,16u,18u,19u})c.r[r].sd[0]=std::int16_t(random());put(stack+112,std::uint32_t(seed));put(stack+12,std::int32_t(std::int16_t(random())));put(stack+16,std::int32_t(std::int16_t(random())));c.budget=1636;}
  if(i==90)c.budget=0;
  if(i==91)g_watch_on=true;
  if(i==92)g_ram[input]|=0x80;
  if(i==93){if(stereo)c.r[25].d[0]=input;else c.r[6].d[0]=input;}
  const auto original=c;auto newer=c;std::memcpy(before.data(),g_ram,kRamSize);
  const bool a=stereo?baseline::decode_adx_stereo_block(c):baseline::decode_adx_mono_block(c);
  std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(g_ram,before.data(),kRamSize);
  const bool b=stereo?changed::decode_adx_stereo_block(newer):changed::decode_adx_mono_block(newer);
  assert(a==b);assert(!std::memcmp(&c,&newer,sizeof c));assert(!std::memcmp(expected.data(),g_ram,kRamSize));
  if(i<90){assert(a);}
  if(!a){assert(!std::memcmp(&original,&c,sizeof c));assert(!std::memcmp(before.data(),g_ram,kRamSize));}
  g_watch_on=false;++cases;
 }
 std::cout<<"production adapter differential "<<cases<<" full CPU/RAM cases\n";
}
