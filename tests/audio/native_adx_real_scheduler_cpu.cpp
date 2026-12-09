#include "adx_differential_fixture.hpp"
namespace ps2 {

unsigned mono_pairs=0,stereo_pairs=0;
void mono_pair(Cpu&c){at1_native_music::decode_adx_pair(c);++mono_pairs;}
void stereo_pair(Cpu&c){at1_native_music::decode_adx_stereo_pair(c);++stereo_pairs;}

}
#include "native_adx_scheduler_aot.inc"

using fixture::AdxJob;
int main(int argc,char**argv) try {
 using namespace ps2;
 auto check=[](bool ok){if(!ok)throw std::runtime_error("real scheduler check");};
 check(argc==2);fixture::load_retail_ram(argv[1]);
 struct Record{int h[4],coef[2];std::vector<unsigned char> data;};
 std::vector<Record> records;unsigned id;std::string hex;
 while(std::cin>>id){check(id==records.size());Record r;for(auto &v:r.h)std::cin>>v;for(auto &v:r.coef)std::cin>>v;std::cin>>hex;check(hex.size()==8*36*2);for(unsigned i=0;i<hex.size();i+=2)r.data.push_back(std::stoul(hex.substr(i,2),nullptr,16));records.push_back(r);}
 check(records.size()==121);
 fixture::AdxComparison comparison;unsigned cases=0,decoded=0;
 const unsigned jobs=0x8e1108,stack=0x1f00000,done=0x123456;
 for(unsigned base=0;base<121;base+=16)for(unsigned mode=0;mode<3;++mode){
  unsigned active=std::min(16u,121-base);
  std::memset(g_ram+jobs,0,16*sizeof(AdxJob));
  for(unsigned slot=0;slot<16;++slot){
   AdxJob j{};j.reserved[0]=slot<active?1:0;j.phase=1;j.channels=2;j.blocks=16;j.completed=0xdeadbeef;
   j.input=0x1800000+slot*0x4000;j.left=j.input+0x1000;j.right=j.input+0x2000;
   if(slot<active){const auto&r=records[base+slot];j.left_history[0]=r.h[0];j.left_history[1]=r.h[1];j.right_history[0]=r.h[2];j.right_history[1]=r.h[3];j.coefficients[0]=r.coef[0];j.coefficients[1]=r.coef[1];std::memcpy(g_ram+j.input,r.data.data(),r.data.size());}
   if(mode==1){j.reserved[0]=(slot%4==0)?0:1;j.phase=slot%4;}
   if(slot>=active)j.reserved[0]=0;
   std::memcpy(g_ram+jobs+slot*sizeof(AdxJob),&j,sizeof j);std::memset(g_ram+j.left,0xa5,512);std::memset(g_ram+j.right,0x5a,512);
  }
  st32(0x8fb3e4,0);st32(0x8e1100,0);
  Cpu a{};a.r[29].d[0]=stack;a.r[31].d[0]=done;a.budget=mode==2?500:10000000;a.pc=0x3ac278;
  const auto [b,expected_polls]=comparison.run(a,check,
      [](Cpu &cpu){original::unit_00AB(cpu,18,0);},[](Cpu &cpu){native::unit_00AB(cpu,18,0);});
  if(mode!=2){check(b.pc==done&&b.r[29].w[0]==stack);
   for(unsigned slot=0;slot<16;++slot) {
    const auto address=jobs+slot*sizeof(AdxJob);
    AdxJob job;
    std::memcpy(&job,comparison.before.data()+address,sizeof job);
    const bool runs=job.reserved[0]==1&&(job.phase==1||job.phase==2);
    check(ld32(address+offsetof(AdxJob,phase))==(runs?3:job.phase));
    check(ld32(address+offsetof(AdxJob,completed))==(runs?16:job.completed));
    decoded+=runs;
    if(!runs) for(const auto output:{job.left,job.right})
        check(!std::memcmp(comparison.before.data()+output,g_ram+output,512));
   }
  }else check(expected_polls>0&&b.pc!=done);
  ++cases;
 }
 check(stereo_pairs>0&&mono_pairs==0&&decoded>=121);
 std::cout<<"{\"tracks\":121,\"cases\":"<<cases<<",\"completed_jobs\":"<<decoded<<",\"native_pairs\":"<<stereo_pairs<<"}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
