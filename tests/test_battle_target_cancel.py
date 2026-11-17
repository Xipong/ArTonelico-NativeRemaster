"""Original battle target cancellation, without attacking or committing a target."""
import os
import shlex
import subprocess
from pathlib import Path
import test_battle_desktop_pointer as base

OBSERVE=r'''
unsigned post_fault=0;
void observe(Cpu &c,bp::Seam seam){
 co.battle_observe(c,seam,ram());
 if(seam!=bp::Seam::before_target_selector||!post_fault)return;
 const auto fault=post_fault;post_fault=0;
 switch(fault){
 case 1:transport.publish_environment({true,false,false,false,7});break;
 case 2:transport.publish_environment({true,true,false,false,8});break;
 case 3:tick+=3;break;
 case 4:st32(B+0xcd224,78);break;
 case 5:st16(TARGET,1);st16(TARGET+2,0);break;
 case 6:st16(TARGET+2,0);break;
 case 7:st16(TARGET+4,999);break;
 case 8:st16(TARGET+104,1);break;
 case 9:st8(ENEMY2+35817,0);break;
 case 10:st32(0xadea28,0x10);break;
 }
}
'''
MAIN=r''' 
int main(int argc,char **argv){try{
 check(argc==2,"ELF");std::ifstream file(argv[1],std::ios::binary);std::vector<char> elf((std::istreambuf_iterator<char>(file)),{});
 check(elf.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
 bp::set_hooks({observe,pressed,kernel::set_battle_target_pointer_focus,
   [](Cpu&c,unsigned p){return co.selector_cancel_pressed(c,{g_ram,kRamSize},p);}});
 check(co.bind_cold_boot(bp::retail_sha256),"ELF binding");
 transport.publish_environment({true,true,false,false,7});
 for(int selected:{0,1}){
  target_birth();st16(TARGET,selected);st16(TARGET+2,1-selected);target_present();
  const auto setters=target_setters,dispatches=dispatch_count;
  const auto before=std::vector<unsigned char>(g_ram+B,g_ram+B+0x1b2ba0);
  check(transport.click(tick,320*65536/640,140*65536/448,true).owned,"target right click not owned");
  target_accept();
  check(g_cpu.r[2].sw[0]==1,"original target cancel did not return1");
  check(target_setters==setters&&dispatch_count==dispatches,"cancel invoked focus setter");
  check(std::equal(before.begin(),before.end(),g_ram+B),"cancel committed target or changed target list");
  check(!co.battle_binding().active,"original return did not retire target owner");
  check(!transport.click(tick,320*65536/640,140*65536/448,true).owned,"same ACK replay after cancel");
  check(ld32(0xadea30)==0&&ld32(0xadea28)==0,"cancel wrote global pad");
 }

 for(unsigned fault=1;fault<=10;++fault){
  transport.publish_environment({true,true,false,false,7});target_birth();target_present();
  check(transport.click(tick,320*65536/640,140*65536/448,true).owned,"queued negative cancel");
  post_fault=fault;target_accept();
  check(g_cpu.r[2].sw[0]==-1,"post-staging stale state emitted cancel");
 }
 transport.publish_environment({true,true,false,false,7});target_birth();target_present();
 check(transport.click(tick,320*65536/640,140*65536/448,true).owned,"queued arbitration cancel");
 setup_cpu();auto &c=g_cpu;c.r[4].w[0]=TARGET;c.r[29].w[0]=SP-48;c.r[31].w[0]=0x1d14f8;
 st32(SP-8,0x1cf874);st32(SP+40,0x1d12d8);bp::notify(c,bp::Seam::before_target_selector);
 c.r[29].w[0]-=16;
 check(co.selector_pressed(c,{g_ram,kRamSize},0x2000)==0x2000,"native confirm not preserved");
 check(co.selector_cancel_pressed(c,{g_ram,kRamSize},0)==0,"native confirm left queued cancel");
 target_accept();check(g_cpu.r[2].sw[0]==-1,"cancel replayed after native confirm");
 for(bool wide:{false,true}){
  transport.publish_environment({true,true,false,wide,7});target_birth();
  check(!transport.click(tick,100,100,true).owned,"target birth invented cancel surface");
  target_present();
  if(wide)check(!transport.click(tick,100,100,true).owned,"wide target cancel enabled");
 }
 transport.publish_environment({true,true,false,false,7});birth();present();
 const auto blocked=transport.click(tick,100,100,true);desktop_input::PointerCommand command{};
 check(!transport.take(tick,blocked.generation,command),"command stage queued target cancel");
 Cpu inert{};inert.pc=123;inert.budget=42;const auto saved=inert;bp::set_hooks({});
 check(bp::scoped_cancel_read(inert,17)==17&&!std::memcmp(&inert,&saved,sizeof inert),"default cancel hook not inert");
 co.cancel();std::cout<<"battle desktop kernel/coordinator immutable ACK + original setter/command/target PASS\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
'''

def test_battle_target_original_cancel(tmp_path):
    old=base.HARNESS
    old_runtime=base.RUNTIME
    old_checked=base.checked
    anchor='void observe(Cpu &c,bp::Seam seam){co.battle_observe(c,seam,ram());}'
    assert old.count(anchor)==1
    base.HARNESS=old[:old.index('int main(int argc,char **argv)')].replace(anchor,OBSERVE)+MAIN
    base.RUNTIME=base.ROOT/'upstream/runtime'
    def checked(args):
        args=list(map(str,args))
        if '-std=c++20' in args:
            source=next(Path(x) for x in args if x.endswith('/battle-desktop.cpp'))
            text=source.read_text()
            anchor='if(e==294){target_commit_native(c,0,d);return;}'
            assert text.count(anchor)==1
            source.write_text(text.replace(anchor,'if(e==294)throw std::runtime_error("forbidden attack target commit");'))
            args=shlex.split(args[0])+args[1:]
            if 'clang' not in Path(args[0]).name:
                args+=['-Wno-error=class-memaccess','-Wno-error=misleading-indentation']
            if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1':
                args+=['-fsanitize=address,undefined','-fno-omit-frame-pointer']
        result=subprocess.run(args,capture_output=True,text=True,timeout=180)
        assert result.returncode==0,result.stdout+result.stderr
        return result.stdout
    base.checked=checked
    try:
        base.test_battle_desktop_kernel_coordinator(tmp_path)
    finally:
        base.HARNESS=old
        base.RUNTIME=old_runtime
        base.checked=old_checked


def test_battle_original_click_regression(tmp_path):
    """Keep the existing full Attack/target setter and native-input contract."""
    old_runtime,old_checked=base.RUNTIME,base.checked
    base.RUNTIME=base.ROOT/'upstream/runtime'
    def checked(args):
        args=list(map(str,args))
        if '-std=c++20' in args:
            args=shlex.split(args[0])+args[1:]
            if 'clang' not in Path(args[0]).name:
                args+=['-Wno-error=class-memaccess','-Wno-error=misleading-indentation']
            if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1':
                args+=['-fsanitize=address,undefined','-fno-omit-frame-pointer']
        result=subprocess.run(args,capture_output=True,text=True,timeout=180)
        assert result.returncode==0,result.stdout+result.stderr
        return result.stdout
    base.checked=checked
    try:
        base.test_battle_desktop_kernel_coordinator(tmp_path)
    finally:
        base.RUNTIME,base.checked=old_runtime,old_checked
