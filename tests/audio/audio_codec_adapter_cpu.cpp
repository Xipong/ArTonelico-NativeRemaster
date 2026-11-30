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

template<ps2::source_memory_revision::Proof proof,unsigned address,std::size_t N>
void source_proof_contract() {
 using namespace ps2;
 namespace proofs=source_memory_revision;
 std::uint32_t code[N];std::memcpy(code,g_ram+address,sizeof code);
 const auto matches=[&] {return changed::adx_source_matches<proof,address>(code);};
 proofs::replace_ram(g_ram);assert(matches());
 for(unsigned i=0;i<10000;++i)assert(matches());
 // A controlled unnotified mutation proves that a warm call did not read
 // the immutable source again. The store boundary below revokes that proof.
 const auto saved=g_ram[address];g_ram[address]^=1;assert(matches());
 scene_registry_revision::written_ram(address-1,2);assert(!matches());
 copy_to_ram(address,&saved,1);assert(matches());
 for(unsigned at:{address,address+unsigned(sizeof code)-1,0xa736c8u,0xa73707u}) {
  const auto old=g_ram[at],bad=std::uint8_t(old^1);
  copy_to_ram(at,&bad,1);assert(!matches());
  copy_to_ram(at,&old,1);assert(matches());
 }
 // Source writes in an unrelated proof must not force re-verification.
 const auto before=proofs::revision(g_ram,proof);
 const unsigned elsewhere=address<0x3c0000?0x3c0418:0x3bfe58;
 const auto other=g_ram[elsewhere];copy_to_ram(elsewhere,&other,1);
 assert(proofs::revision(g_ram,proof)==before && matches());
 g_ram[address]^=1;proofs::replace_ram(g_ram);assert(!matches());
 copy_to_ram(address,&saved,1);assert(matches());
 proofs::replace_ram(nullptr);assert(matches());
 g_ram[address]^=1;assert(!matches());g_ram[address]=saved;assert(matches());
 proofs::replace_ram(g_ram);assert(matches());
}

int main(){
 using namespace ps2;init_code();std::mt19937 random(833);unsigned cases=0;
 namespace proofs=source_memory_revision;
 source_proof_contract<proofs::Proof::adx_pair,0x3bfeb8,44>();
 source_proof_contract<proofs::Proof::adx_stereo_pair,0x3c04e8,92>();
 source_proof_contract<proofs::Proof::adx_mono_block,0x3bfe58,73>();
 source_proof_contract<proofs::Proof::adx_stereo_block,0x3c0418,151>();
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
  unsigned damaged=0;std::uint8_t saved=0;
  if(i>=94 && i!=98) {
   damaged=i==96?0xa736c8:i==97?0xa73707:
       stereo?(i==95?0x3c0673:0x3c0418):(i==95?0x3bff7b:0x3bfe58);
   saved=g_ram[damaged];const auto bad=std::uint8_t(saved^1);
   if(i==99){g_ram[damaged]=bad;proofs::replace_ram(g_ram);}
   else copy_to_ram(damaged,&bad,1);
  }
  const auto original=c;auto newer=c;std::memcpy(before.data(),g_ram,kRamSize);
  const bool a=stereo?baseline::decode_adx_stereo_block(c):baseline::decode_adx_mono_block(c);
  std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(g_ram,before.data(),kRamSize);
  const bool b=stereo?changed::decode_adx_stereo_block(newer):changed::decode_adx_mono_block(newer);
  assert(a==b);assert(!std::memcmp(&c,&newer,sizeof c));assert(!std::memcmp(expected.data(),g_ram,kRamSize));
  if(i<90){assert(a);}
  if(!a){assert(!std::memcmp(&original,&c,sizeof c));assert(!std::memcmp(before.data(),g_ram,kRamSize));}
  if(damaged)copy_to_ram(damaged,&saved,1);
  g_watch_on=false;++cases;
 }
 std::cout<<"production adapter differential "<<cases<<" full CPU/RAM cases\n";
 std::cout<<"ADX proofs: warm reuse, code/table drift, overlapping writes and RAM replacement\n";
}
