"""Source-owned wheel: original directional selector/setter, never target commit."""
import os
from pathlib import Path
import shlex
import subprocess
import test_battle_desktop_pointer as base
from test_battle_target_cancel import OBSERVE

MAIN=r'''
int main(int argc,char **argv){try{
 check(argc==2,"ELF");std::ifstream file(argv[1],std::ios::binary);std::vector<char> elf((std::istreambuf_iterator<char>(file)),{});
 check(elf.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
 bp::set_hooks({observe,pressed,kernel::set_battle_target_pointer_focus,
   [](Cpu&c,unsigned p){return co.selector_cancel_pressed(c,{g_ram,kRamSize},p);},
   [](Cpu&c,unsigned p,bool down){return co.battle_navigation_pressed(c,{g_ram,kRamSize},p,down);}});
 check(co.bind_cold_boot(bp::retail_sha256),"ELF binding");
 transport.publish_environment({true,true,false,false,7});
 for(int n:{2,8})for(int initial=0;initial<n;++initial)for(int direction:{-1,1}){
  target_birth();
  for(int i=0;i<n;++i){const unsigned a=A+35904*(i+1);
   st32(a+32,1);st32(a+36,201+i);st8(a+8,1);st8(a+35817,1);st8(a+35792,1);st8(a+35793,1);
   st16(TARGET+4+2*i,201+i);st16(TARGET+44+2*i,201+n-1-i);
  }
  st16(TARGET+84,n);st16(TARGET+86,n);st16(TARGET,initial);st16(TARGET+2,n-1-initial);
  target_present();const auto before=dispatch_count;
  check(transport.wheel(tick,320*65536/640,140*65536/448,-direction).owned,"wheel surface");
  click(320,140); // queued confirm must be discarded after navigation
  target_accept();const int h=(n-1-initial+direction+n)%n;
  check(ld16(TARGET+2)==h&&ld16(TARGET)==n-1-h,"original directional wrap/focus mismatch");
  check(g_cpu.r[2].sw[0]==-1&&co.battle_binding().active,"wheel changed native battle stage");
  check(desktop_input::keyboard_navigation().active(tick,transport.environment()),"wheel revoked authenticated keyboard lease");
  check(dispatch_count==before&&ld16(TARGET+104)==0,"wheel used host dispatch/target commit");
  check(ld32(0xadea30)==0&&ld32(0xadea28)==0,"wheel changed pad");
  target_accept();check(g_cpu.r[2].sw[0]==-1&&ld16(TARGET)==n-1-h,"queued click or wheel replay");
  target_present();check(transport.wheel(tick,320*65536/640,140*65536/448,direction).owned,"new ACK did not rearm wheel");
  target_accept();check(ld16(TARGET)==initial,"reverse wheel did not restore original selected target");
 }

 for(unsigned fault=1;fault<=10;++fault){
  transport.publish_environment({true,true,false,false,7});target_birth();target_present();
  check(transport.wheel(tick,320*65536/640,140*65536/448,1).owned,"negative wheel queue");
  post_fault=fault;target_accept();
  check(g_cpu.r[2].sw[0]==-1,"stale wheel changed stage");
  if(fault!=5&&fault!=10)check(ld16(TARGET)==0,"stale wheel changed target");
 }
 transport.publish_environment({true,true,false,false,7});target_birth();
 st16(TARGET+84,1);st16(TARGET+86,1);st16(TARGET+4,202);st16(TARGET+44,202);st16(TARGET,0);st16(TARGET+2,0);
 target_present();transport.wheel(tick,320*65536/640,140*65536/448,1);target_accept();
 check(ld16(TARGET)==0&&g_cpu.r[2].sw[0]==-1,"single target wheel changed state");
 target_birth();target_present();transport.wheel(tick,-1,100,1);target_accept();
 check(ld16(TARGET)==0&&g_cpu.r[2].sw[0]==-1,"outside wheel accepted");
 target_birth();target_ack_success=false;target_present();target_ack_success=true;
 check(!transport.wheel(tick,100,100,1).owned,"failed ACK wheel enabled");
 target_birth();target_present();transport.wheel(tick,320*65536/640,140*65536/448,1);
 setup_cpu();auto &c=g_cpu;c.r[4].w[0]=TARGET;c.r[29].w[0]=SP-48;c.r[31].w[0]=0x1d14f8;
 st32(SP-8,0x1cf874);st32(SP+40,0x1d12d8);bp::notify(c,bp::Seam::before_target_selector);c.r[29].w[0]-=16;
 check(co.selector_pressed(c,{g_ram,kRamSize},0x2000)==0x2000,"native confirmation changed");
 check(co.battle_navigation_pressed(c,{g_ram,kRamSize},0,false)==0&&co.battle_navigation_pressed(c,{g_ram,kRamSize},0,true)==0,"native confirmation left pending wheel");
 target_accept();check(ld16(TARGET)==0&&g_cpu.r[2].sw[0]==-1,"wheel replay after native confirmation");
 transport.publish_environment({true,true,false,true,7});target_birth();target_present();
 check(!transport.wheel(tick,100,100,1).owned,"wide wheel enabled without geometry");
 transport.publish_environment({true,true,false,false,7});birth();present();
 check(transport.wheel(tick,100,100,1).owned,"command wheel surface missing");accept();check(ld16(W+1068)==1,"outside proven ring geometry moved command");
 bp::set_hooks({});Cpu inert{};const auto saved=inert;
 check(bp::scoped_navigation_read(inert,17,false)==17&&bp::scoped_navigation_read(inert,19,true)==19&&!std::memcmp(&inert,&saved,sizeof inert),"default navigation hook not inert");
 co.cancel();std::cout<<"battle desktop kernel/coordinator immutable ACK + original setter/command/target PASS\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
'''

def test_original_target_wheel(tmp_path):
    old_harness,old_runtime,old_checked=base.HARNESS,base.RUNTIME,base.checked
    prefix=old_harness[:old_harness.index('int main(int argc,char **argv)')]
    for a,b in [
        ('void observe(Cpu &c,bp::Seam seam){co.battle_observe(c,seam,ram());}',OBSERVE),
        ('void target_present(int offset=0,bool scratch=false){','bool target_ack_success=true;\nvoid target_present(int offset=0,bool scratch=false){'),
        ('bp::notify(c,bp::Seam::target_draw_end);submit();','bp::notify(c,bp::Seam::target_draw_end);submit(target_ack_success);')]:
        assert prefix.count(a)==1
        prefix=prefix.replace(a,b)
    base.HARNESS=prefix+MAIN
    base.RUNTIME=base.ROOT/'upstream/runtime'
    def checked(args):
        args=list(map(str,args))
        if '-std=c++20' in args:
            source=next(Path(x) for x in args if x.endswith('/battle-desktop.cpp'))
            text=source.read_text()
            for a,b in [
                ('if(e==294){target_commit_native(c,0,d);return;}','if(e==294)throw std::runtime_error("forbidden attack target commit");'),
                ('if(e==272){target_query_native(c,0,d);return;}','if(e==286||e==279){c.pc=c.r[31].w[0];return;}if(e==272){target_query_native(c,0,d);return;}')]:
                assert text.count(a)==1
                text=text.replace(a,b)
            source.write_text(text)
            args=shlex.split(args[0])+args[1:]
            if 'clang' not in Path(args[0]).name:
                args+=['-Wno-error=class-memaccess','-Wno-error=misleading-indentation']
            if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1':
                args+=['-fsanitize=address,undefined','-fno-omit-frame-pointer']
        result=subprocess.run(args,capture_output=True,text=True,timeout=180)
        assert result.returncode==0,result.stdout+result.stderr
        return result.stdout
    base.checked=checked
    try:base.test_battle_desktop_kernel_coordinator(tmp_path)
    finally:base.HARNESS,base.RUNTIME,base.checked=old_harness,old_runtime,old_checked
