#include "adx_differential_fixture.hpp"
namespace ps2 {

unsigned mono_pairs=0,stereo_pairs=0;
void mono_pair(Cpu&c){at1_native_music::decode_adx_pair(c);++mono_pairs;}
void stereo_pair(Cpu&c){at1_native_music::decode_adx_stereo_pair(c);++stereo_pairs;}

}
#include "native_adx_job_aot.inc"

using fixture::AdxJob;
int main(int argc,char**argv) try {
 using namespace ps2;unsigned cases=0,checks=0;
 auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("decode job check "+std::to_string(checks)+" case "+std::to_string(cases));};
 check(argc==2);fixture::load_retail_ram(argv[1]);
 std::mt19937 random(519903);fixture::AdxComparison comparison;
 const unsigned job=0x1800000,input=0x1801000,left=0x1802000,right=0x1804000,stack=0x1810000,done=0x123456;
 auto scenario=[&](unsigned phase,unsigned channels,unsigned blocks,int marker,int budget){
  ++cases;AdxJob j{};j.phase=phase;j.completed=0xdeadbeef;j.channels=channels;j.input=input;j.blocks=blocks;j.left=left;j.right=right;
  for(auto*p:{j.left_history,j.right_history,j.coefficients})for(unsigned i=0;i<2;++i)p[i]=std::int16_t(random());
  j.seed=random();j.multiplier=std::int16_t(random());j.increment=std::int16_t(random());
  std::memcpy(g_ram+job,&j,sizeof j);
  for(unsigned i=0;i<32*18;++i)g_ram[input+i]=random();
  for(unsigned i=0;i<32;++i)g_ram[input+18*i]&=127;
  if(marker>=0)g_ram[input+18*unsigned(marker)]|=128;
  for(unsigned i=0;i<4096;++i){g_ram[left+i]=random();g_ram[right+i]=random();}
  st32(0x8fb3e4,0);st32(0x8e1100,0);
  auto a=fixture::randomized_cpu(random);a.r[4].d[0]=job;a.r[29].d[0]=stack;a.r[31].d[0]=done;a.budget=budget;a.pc=0x3ac180;
  const auto b=comparison.run(a,check,[](Cpu &cpu){original::unit_00AB(cpu,13,0);},
                                      [](Cpu &cpu){native::unit_00AB(cpu,13,0);}).cpu;
  if(budget==1000000){check(b.pc==done);check(ld32(job+12)==((phase==1||phase==2)?3:phase));}
  if((phase==1||phase==2)&&marker<0&&budget==1000000){check(ld32(job+16)==blocks);if(channels==2)check(ld32(0x8e1100)==(blocks&1));}
 };
 for(unsigned phase:{0u,1u,2u,3u,4u})for(unsigned channels:{1u,2u})for(unsigned blocks:{0u,1u,2u,3u,4u,8u,32u})for(int marker:{-1,0,int(blocks?blocks-1:0)})scenario(phase,channels,blocks,marker,1000000);
 for(unsigned channels:{1u,2u})for(unsigned blocks:{2u,8u})for(int budget:{0,500,1000,1700,3000})scenario(1,channels,blocks,-1,budget);
 scenario(1,2,2,-1,1000000);
 scenario(1,2,2,-1,1500);
 std::cout<<"{\"cases\":"<<cases<<",\"checks\":"<<checks<<",\"native_mono_pairs\":"<<mono_pairs<<",\"native_stereo_pairs\":"<<stereo_pairs<<",\"preemptions\":"<<polls<<"}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
