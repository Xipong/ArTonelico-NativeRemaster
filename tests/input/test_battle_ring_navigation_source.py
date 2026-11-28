"""Private original ring update/selector qualification; no mouse admission yet."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import os,shlex,subprocess
import test_battle_desktop_pointer as base
import test_native_battle_pointer as fixture
MAIN=r'''
int main(int argc,char **argv){try{
 check(argc==2,"ELF");std::ifstream file(argv[1],std::ios::binary);std::vector<char> elf((std::istreambuf_iterator<char>(file)),{});
 check(elf.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
 bp::set_hooks({observe,pressed,kernel::set_battle_target_pointer_focus});check(co.bind_cold_boot(bp::retail_sha256),"ELF binding");transport.publish_environment({true,true,false,7});
 unsigned cases=0;
 for(bool pressed_edge:{false,true})for(unsigned pad:{0x20u,0x80u})for(int initial=0;initial<3;++initial){
  birth();Cpu init{};init.r[4].w[0]=W;init.r[29].w[0]=SP;init.r[31].w[0]=0x77777770;init.budget=100000;ring_ctor_native(init,0,0);
  const auto flags=ld64(W+1072),extra=ld64(W+1080);const auto speed=ld32(W+1480);birth();st64(W+1072,flags);st64(W+1080,extra);st32(W+1480,speed);st32(W+1472,speed);st16(W+1068,initial);Cpu phase{};phase.r[4].w[0]=W;phase.r[31].w[0]=0x77777770;phase.budget=10000;phase_native(phase,0,0);st32(W+1464,ld32(W+1468));
  st32(0xadea28,pad);const auto before=dispatch_count;accept(pressed_edge?pad:0);
  check(ld16(W+1068)==unsigned(pressed_edge?(initial+(pad==0x20?1:2))%3:initial),"original ring selector edge/repeat mismatch");
  check(dispatch_count==before,"ring dispatched checked setter");
  check(g_cpu.r[2].sw[0]==-1,"ring navigation exited command stage");
  check((ld32(W+1472)>>31)==unsigned(pad==0x80),"native animation sign mismatch");
  st32(0xadea28,0);st32(0xadea30,0);accept();check(ld16(W+1068)==unsigned(pressed_edge?(initial+(pad==0x20?1:2))%3:initial),"neutral ring input replay");++cases;
 }
 std::cout<<"battle desktop kernel/coordinator immutable ACK + original setter/command/target PASS\n";
 std::cout<<"original ring directional cases "<<cases<<" PASS\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
'''
def test_original_ring_navigation(tmp_path):
 old=(base.HARNESS,base.RUNTIME,base.checked)
 base.HARNESS=base.HARNESS.split('int main(int argc,char **argv)')[0]+MAIN
 base.RUNTIME=base.ROOT/'upstream/runtime'
 def checked(args):
  args=list(map(str,args))
  if '-std=c++20' in args:
   source=next(Path(x) for x in args if x.endswith('/battle-desktop.cpp'));text=source.read_text()
   raw=(base.GENERATED/'unit_0007.cpp').read_text();base.battle.transform_unit('unit_0007.cpp',raw)
   decl=''.join('void '+n+'(Cpu&,unsigned,unsigned);\n' for n in ['move_native','ring_ctor_native','icon_ctor_native','selector_ctor_native','animation_ctor_native'])
   a='void unit_0007(Cpu &c,unsigned e,unsigned d){';assert text.count(a)==1
   text=text.replace(a,decl+a+'if(e==148){move_native(c,0,d);return;}')
   text+=fixture.wrap('move_native',fixture.part(raw,0x11efbc,0x11f31c))
   for name,unit,lo,hi in [('ring_ctor_native','006E',0x2b9a28,0x2b9b50),('icon_ctor_native','006E',0x2b99f8,0x2b9a28),('selector_ctor_native','0007',0x11e6d4,0x11e7ac),('animation_ctor_native','000F',0x13ce0c,0x13ce60)]:
    original=(base.GENERATED/f'unit_{unit}.cpp').read_text()
    text+=fixture.wrap(name,fixture.part(original,lo,hi))
   for a,b in [('void unit_006E(Cpu &c,unsigned e,unsigned d){','void unit_006E(Cpu &c,unsigned e,unsigned d){if(e==127){icon_ctor_native(c,0,d);return;}'),('void unit_000F(Cpu &c,unsigned e,unsigned d){','void unit_000F(Cpu &c,unsigned e,unsigned d){if(e==138){animation_ctor_native(c,0,d);return;}'),('if(e==148){move_native(c,0,d);return;}','if(e==148){move_native(c,0,d);return;}if(e==127){selector_ctor_native(c,0,d);return;}')]:
    assert text.count(a)==1;text=text.replace(a,b)
   source.write_text(text)
   args=shlex.split(args[0])+args[1:]
   if 'clang' not in Path(args[0]).name:args+=['-Wno-error=class-memaccess','-Wno-error=misleading-indentation']
   if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1':args+=['-fsanitize=address,undefined','-fno-omit-frame-pointer']
  p=subprocess.run(args,capture_output=True,text=True,timeout=180)
  assert p.returncode==0,p.stdout+p.stderr
  return p.stdout
 base.checked=checked
 try:base.test_battle_desktop_kernel_coordinator(tmp_path)
 finally:base.HARNESS,base.RUNTIME,base.checked=old
