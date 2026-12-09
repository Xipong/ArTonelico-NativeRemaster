#include "adx_differential_fixture.hpp"
namespace ps2 {

unsigned native_pairs=0;
void pair(Cpu&c){at1_native_music::decode_adx_stereo_pair(c);++native_pairs;}
}
#include "native_adx_stereo_aot.inc"
int main(int argc,char**argv) try {
 using namespace ps2;unsigned cases=0,checks=0;
 auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("stereo ADX check "+std::to_string(checks)+" case "+std::to_string(cases));};
 check(argc==2);fixture::load_retail_ram(argv[1]);
 std::mt19937 random(9903);fixture::AdxComparison comparison;
 const unsigned input=0x1800000,left=0x1801000,right=0x1802000;
 auto state=[&](){auto c=fixture::randomized_cpu(random);c.r[15].d[0]=input;c.r[25].d[0]=left;c.r[8].d[0]=right;c.r[21].d[0]=65535;c.r[22].d[0]=32768;c.r[24].d[0]=32767;for(unsigned r:{20,23})c.r[r].d[0]=1+random()%32768;for(unsigned r:{10,13,14,16,18,19})c.r[r].sd[0]=std::int16_t(random());c.budget=int(random()%200)-100;c.pc=0x3c04e8;return c;};
 auto run=[&](Cpu original,bool loop){
  ++cases;for(unsigned i=0;i<64;++i){g_ram[left+i]=std::uint8_t(random());g_ram[right+i]=std::uint8_t(random());}
  comparison.run(original,check,loop ? original_loop::run : original_pair::run,loop ? native_loop::run : pair);
 };
 // Exercise both channel byte values, independent scales and histories,
 // clipping, predictor overflow and aliased PCM destinations.
 for(unsigned byte=0;byte<256;++byte)for(unsigned mode=0;mode<8;++mode){auto c=state();g_ram[input]=byte;g_ram[input+18]=(mode&1)?byte:255-byte;
  if(mode==0)c.r[23].d[0]=1;
  if(mode==1){c.r[20].d[0]=c.r[23].d[0]=32768;for(unsigned r:{10,13,14,16,18,19})c.r[r].sd[0]=-32768;}
  if(mode==2){c.r[18].sd[0]=-3667;c.r[19].sd[0]=7334;}
  if(mode==3)c.r[8].d[0]=left;
  if(mode==4)c.r[8].d[0]=left+2;
  if(mode==5)c.r[25].d[0]=right+2;
  if(mode==6)c.r[25].d[0]=input+18;
  if(mode==7){c.r[8].d[0]=input;c.r[25].d[0]=input+18;}
  run(c,false);
 }
 for(unsigned i=0;i<512;++i){auto c=state();g_ram[input]=random();g_ram[input+18]=random();run(c,false);}
 for(int budget:{-100,-1,0,1,80,83,86,92,10000})for(unsigned pairs:{1u,2u,16u}){auto c=state();c.budget=budget;c.r[30].sd[0]=int(pairs*2)-2;for(unsigned i=0;i<34;++i)g_ram[input+i]=random();run(c,true);}
 // Compare editable table entries and PCM that overlaps the lookup table.
 for (unsigned i=0;i<16;++i) {
  auto c=state();
  std::uint32_t delta=random();
  std::memcpy(g_ram+0xa736c8+4*i,&delta,4);
  g_ram[input]=g_ram[input+18]=i;
  c.r[25].w[0]=0xa736c8+4*i;
  run(c,false);
 }
 std::cout<<"{\"cases\":"<<cases<<",\"checks\":"<<checks<<",\"native_pairs\":"<<native_pairs<<",\"preemptions\":"<<polls<<"}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
