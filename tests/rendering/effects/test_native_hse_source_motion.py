"""Real source motion advances the existing lifecycle/wrapper/HSE path."""
import os,subprocess
from pathlib import Path
from test_native_hse_owner_hooks import test_hse_owner_hooks as prepare_hooks,ROOT,hooks
from test_native_hse_wrapper import source_unit

def test_hse_source_motion(tmp_path):
    prepare_hooks(tmp_path)
    source=(tmp_path/'owner-hooks.cpp').read_text()
    marker='// Private-input source-state fixture;';assert source.count(marker)==1
    source,main=source.split(marker)
    source='#include "ps2/vu.hpp"\n'+source
    source=hooks.replace_once(source,'void unit_000E(Cpu&c,unsigned entry,unsigned depth)','void motion_initialize(Cpu&c,unsigned entry,unsigned depth)')
    source+='namespace gen {\n'
    body=source_unit(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/'unit_000E.cpp','000E',0x1387fc,0x1388d4,'a51f02558453d7131891dac4a6fb153ddccd0b93fb4a4e4f91cfa5be95f54b4d')
    source+=hooks.replace_once(body,'void unit_000E(','void motion_advance(')
    source+='''void unit_000E(Cpu&c,unsigned entry,unsigned depth){
 if(entry==18)motion_initialize(c,entry,depth);
 else if(entry==38||entry==41)motion_advance(c,entry,depth);
 else throw std::runtime_error("unsupported motion source dispatch");
}\n}\n'''+marker
    replacement='''if(x==320){
   configure(320,false);const auto motion=owner+1888;
   st64(motion,0x100);st16(motion+2,2);st16(motion+32,0);
   for(unsigned i=0;i<4;++i){st32(motion+48+i*4,f32(i==0?1.0f:0.0f));st32(motion+64+i*4,0);}
   st32(motion+36,0);st32(motion+40,0);st32(motion+44,0);
   st32(motion+96,f32(322));st32(motion+100,f32(224));st32(motion+104,f32(100));st32(motion+108,f32(1));
  }else{
   set32(c.r[4],owner+1888);set32(c.r[31],0xdeadbeef);c.budget=10000000;gen::unit_000E(c,38,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);
  }
  assert(ld32(owner+1904)==f32(float(x))&&ld16(owner+1890)==322-x);
  wrapper();assert(ld16(owner+1890)==322-x);'''
    main=hooks.replace_once(main,'configure(x,x!=320);wrapper();',replacement)
    marker=' const auto prior=gen::actor_generation;owner_reset();'
    main=hooks.replace_once(main,marker,''' // Terminal motion cannot continue advancing when the source countdown ends.
 for(unsigned i=0;i<8;++i){set32(c.r[4],owner+1888);set32(c.r[31],0xdeadbeef);gen::unit_000E(c,38,0);assert(c.pc==0xdeadbeef&&ld16(owner+1890)==0&&ld32(owner+1904)==f32(322));}
 assert((ld64(owner+1888)&256)==0&&(ld64(owner+1888)&512)!=0);
 // Source pause and acceleration order: position uses old velocity, then
 // velocity receives acceleration. Disabled integration preserves countdown.
 st64(owner+1888,0);st16(owner+1890,3);st32(owner+1904,f32(10));
 st32(owner+1936,f32(1));st32(owner+1952,f32(1));st32(owner+1984,f32(16));
 set32(c.r[4],owner+1888);set32(c.r[31],0xdeadbeef);gen::unit_000E(c,38,0);
 assert(ld32(owner+1904)==f32(10)&&ld16(owner+1890)==3);
 st64(owner+1888,0x100);st16(owner+1890,3);
 unsigned expected_x[]={11,13,16};
 for(unsigned i=0;i<3;++i){set32(c.r[4],owner+1888);set32(c.r[31],0xdeadbeef);gen::unit_000E(c,38,0);assert(c.pc==0xdeadbeef&&ld32(owner+1904)==f32(float(expected_x[i]))&&ld16(owner+1890)==2-i);}

 std::cout<<"actual source motion 320->321->322; countdown2->1->0 and terminal clamp PASS\\n";
'''+marker)
    cpp=tmp_path/'source-motion.cpp';cpp.write_text(source+main);exe=tmp_path/'source-motion'
    subprocess.run(['g++','-std=c++20','-mavx2','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests/rendering/effects'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(exe)],check=True)
    env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','AT1_PRIVATE_HSE_HOOKS':'1'}
    subprocess.run([str(exe),str(tmp_path/'B01_01INI.hse'),os.environ['AT1_ELF'],str(tmp_path),str(tmp_path)],check=True,env=env)
