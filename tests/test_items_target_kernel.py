"""Checked production target selector against original two-dimensional mover."""
import os,shlex,tempfile,subprocess,hashlib
from pathlib import Path
import test_native_items_pointer as old
ROOT=Path(__file__).resolve().parents[1]
def main():
 src=(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/'unit_0007.cpp').read_text()
 assert hashlib.sha256(src.encode()).hexdigest()==old.PINS['0007']
 body=old.wrap('category_move_native',old.part(src,0x11efbc,0x11f238))
 prefix='#include AT1_KERNEL_CPP\n#include "ps2/generated.hpp"\n#include <fstream>\n#include <iostream>\n#include <cstring>\n#include <vector>\n#include <thread>\n'
 prefix+=(ROOT/'tests/items_confirmation_kernel_fixture.cpp').read_text().split('// ORIGINAL FIXTURE HERE')[0]
 prefix+='''
using namespace ps2;constexpr unsigned P=0x1900000,T=P-55072,G=T+1584,S=G+42912;
void check(bool v,const char*s){if(!v)throw std::runtime_error(s);}
namespace ps2 {void dispatch(Cpu&c,unsigned,unsigned depth){++dispatch_count;if(dispatch_mode==1){c.pc|=kUnwind;return;}if(dispatch_mode==2)++kernel::current()->wait_id;if(dispatch_mode==3){c.budget-=257;c.pc=c.r[31].w[0];return;}if(dispatch_mode==4)throw std::runtime_error("partial dispatch");check(c.pc==0x11efbc,"only original mover");category_move_native(c,0,depth);}}
void setup(int ordinal){using namespace ps2::kernel;
 stopped=false;dispatch_mode=0;g_text_call=g_recipe_call=g_battle_call=g_in_handler=g_reschedule=false;g_guest_calls.clear();g_pending_alarms.clear();
 g_threads.clear();Thread t;t.id=1;t.status=kRun;t.stack=T-0x1000;t.stack_size=0x20000;g_threads[1]=t;g_current=1;g_ee_thread=std::this_thread::get_id();
 std::memset(g_ram+T,0,55072+29472);std::memset(&g_cpu,0x5a,sizeof g_cpu);g_cpu.r[4].sd[0]=G;g_cpu.r[16].sd[0]=G;g_cpu.r[17].sd[0]=T;g_cpu.r[28].sd[0]=0xa7ea70;g_cpu.r[29].sd[0]=T-80;g_cpu.r[31].sd[0]=0x328070;g_cpu.pc=0x2c20cc;g_cpu.cop0[12]=0x70010c01;g_cpu.budget=256;
 st32(T-64,0x13cd18);st32(T-16,0x328620);st32(T+54960,0x2c4f80);st32(T+8,T);st32(T+20,0x327cdc);st32(T+24,0x327cfc);st32(T+32,0x327f84);st32(T+432,0x328050);st32(T+1032,1);st32(T+54924,104);
 st32(P+8,P);st32(P+20,0x2c48ec);st32(P+24,0x2c492c);st32(P+1032,1);st32(P+29436,104);st16(G+42896,8);st8(G+51456,1);
 st16(S+1024,4);st16(S+1026,2);st16(S+1028,ordinal%2);st16(S+1030,ordinal/2);st16(S+1036,0x2700);
 for(int i=0;i<8;++i){st8(S+i,3);st16(G+16+5360*i+112,100+i);st8(G+16+5360*i+13,1);st8(G+16+5360*i+40,128);}
}
'''
 end='''
int main(int argc,char**argv){try{
 std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 for(int from=0;from<8;++from)for(int to=0;to<8;++to){setup(from);auto saved=g_cpu;auto count=dispatch_count;check(kernel::select_items_target(g_cpu,T,P,to),"target setter refused");check(dispatch_count==count+unsigned(from!=to)&&ld16(S+1028)==to%2&&ld16(S+1030)==to/2,"original 2D movement");saved.budget=g_cpu.budget;check(!std::memcmp(&saved,&g_cpu,sizeof saved),"full target ABI");check(ld32(T+54924)==104&&ld32(T+54928)==0,"setter manufactured effect target");}
 for(int fault=0;fault<14;++fault){setup(0);switch(fault){case 0:st32(T+1032,2);break;case 1:st16(T,1);break;case 2:st32(T+54960,0);break;case 3:st32(T-16,0);break;case 4:g_cpu.r[29].w[0]+=16;break;case 5:g_cpu.r[31].w[0]=0;break;case 6:g_cpu.budget=255;break;case 7:st32(P+29436,105);break;case 8:st8(G+16+4*5360+40,0);break;case 9:g_cpu.r[17].w[0]=0;break;case 10:g_cpu.cop0[12]|=2;break;case 11:st8(S+1,0);break;case 12:st16(S+1038,0x40);break;case 13:st16(G+16+4*5360+112,0xffff);break;}
 auto saved=g_cpu;auto count=dispatch_count;std::vector<std::uint8_t>bytes(g_ram,g_ram+kRamSize);check(!kernel::select_items_target(g_cpu,T,P,1),"unsafe target setter accepted");check(!std::memcmp(&saved,&g_cpu,sizeof saved)&&count==dispatch_count&&std::equal(bytes.begin(),bytes.end(),g_ram),"guard mutated state");}
 for(unsigned mode=1;mode<=4;++mode){setup(0);dispatch_mode=mode;bool fatal=false;try{kernel::select_items_target(g_cpu,T,P,1);}catch(...){fatal=true;}check(fatal&&stopped&&kernel::g_recipe_call,"partial target not fatal");}
 std::cout<<"target original 2D setter 64 ABI / 14 guards / 4 fatal PASS\\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\\n';return 1;}}
'''
 with tempfile.TemporaryDirectory() as d:
  d=Path(d);p=d/'kernel.cpp';p.write_text(prefix+body+end);exe=d/'kernel'
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-pthread','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-DAT1_KERNEL_CPP="'+str(ROOT/'upstream/runtime/runtime/src/kernel.cpp')+'"',str(p),'-Wl,--gc-sections','-o',str(exe)],check=True,timeout=240)
  subprocess.run([str(exe),os.environ['AT1_ELF']],check=True,timeout=30)

def test_items_target_kernel(raw_aot):
    main()


if __name__=='__main__':main()
