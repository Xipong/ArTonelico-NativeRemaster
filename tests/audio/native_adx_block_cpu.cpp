#include "adx_differential_fixture.hpp"
namespace ps2 {

unsigned native_pairs=0;
void pair(Cpu&c){at1_native_music::decode_adx_pair(c);++native_pairs;}
}
#include "native_adx_block_aot.inc"
int main(int argc,char**argv) try {
 using namespace ps2;unsigned cases=0,checks=0;
 auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("mono block check "+std::to_string(checks)+" case "+std::to_string(cases));};
 check(argc==2);fixture::load_retail_ram(argv[1]);
 std::mt19937 random(19903);fixture::AdxComparison comparison;
 const unsigned input=0x1800000,output=0x1801000,seed=0x1802000;
 auto state=[&](){auto c=fixture::randomized_cpu(random);c.r[13].d[0]=input;c.r[6].d[0]=output;c.r[18].d[0]=seed;c.r[30].sd[0]=-256;c.r[23].d[0]=0xa70000;for(unsigned r:{5,14,16,17,21,22})c.r[r].sd[0]=std::int16_t(random());c.budget=808+random()%10000;c.pc=0x3bfe58;
  for(unsigned i=0;i<18;++i){g_ram[input+i]=random();}g_ram[input]&=127;for(unsigned i=0;i<2;++i)g_ram[seed+i]=random();c.r[3].d[0]=ld16(input);return c;};
 auto run=[&](Cpu original){
  ++cases;for(unsigned i=0;i<64;++i)g_ram[output+i]=std::uint8_t(random());
  return comparison.run(original,check,original_block::run,native_block::run).cpu;
 };
 for(unsigned i=0;i<512;++i){auto c=state();if(i%4==0){for(unsigned r:{5,14,16,17,21,22})c.r[r].sd[0]=-32768;g_ram[seed]=g_ram[seed+1]=255;}if(i%4==1){c.r[16].sd[0]=-3667;c.r[17].sd[0]=7334;}run(c);}
 // Consecutive block handoff carries exact decoded history and evolving seed.
 {auto c=state();c.budget=10000;for(unsigned i=0;i<8*18;++i)g_ram[input+i]=random();
  for(unsigned i=0;i<8;++i){g_ram[input+18*i]&=127;c.r[3].d[0]=ld16(c.r[13].w[0]);c=run(c);}}
 for(unsigned header:{0u,0x1fffu,0x7fffu})for(unsigned key:{0u,1u,32767u,65535u}){
  auto c=state();g_ram[input]=header>>8;g_ram[input+1]=header;g_ram[seed]=key;g_ram[seed+1]=key>>8;c.r[3].d[0]=ld16(input);run(c);}
 // Real unmodified backedges remain responsible for budget exhaustion.
 for(int budget:{-100,-1,0,1,24,25,100,711,807,808,809,10000}){auto c=state();c.budget=budget;run(c);}
 // Terminal marker takes the original branch without advancing seed/history.
 for(unsigned header:{0x8000u,0xffffu}){auto c=state();g_ram[input]=header>>8;g_ram[input+1]=header;c.r[3].d[0]=ld16(input);run(c);}
 std::cout<<"{\"cases\":"<<cases<<",\"checks\":"<<checks<<",\"native_pairs\":"<<native_pairs<<",\"preemptions\":"<<polls<<"}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
