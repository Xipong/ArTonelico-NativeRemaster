"""Execute dormant/active ownership hooks on the actual private lifecycle."""
import os,subprocess,sys
from pathlib import Path
from test_native_hse_owner_lifecycle import test_hse_owner_lifecycle as prepare_lifecycle,ROOT
sys.path.insert(0,str(ROOT/'tools'))
import instrument_hse_owner_units as hooks

def test_hse_owner_hooks(tmp_path):
    prepare_lifecycle(tmp_path)
    source=(tmp_path/'owner-lifecycle.cpp').read_text()
    for owner in hooks.SPANS:
        original=hooks.body((Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/owner).read_text(),owner)
        source=hooks.replace_once(source,original,hooks.transform_body(original,owner))
    source=hooks.HEADER+source
    marker='std::memcpy(ram.data()+0x100000,elf.data()+0x1000,9938616);'
    source=hooks.replace_once(source,marker,marker+'''
 const bool hook_on=std::getenv("AT1_PRIVATE_HSE_HOOKS")!=nullptr;
 assert(at1_hse_owner_hooks::configure(ram.data(),ram.size(),hook_on));
 at1_hse_owner_hooks::Receipt receipt;
''')
    source=hooks.replace_once(source,' for(unsigned x:{320u,321u,322u}){',''' // The fixture's deliberately throwing alternate services do not execute
 // the original epilogue. Start a fresh, actually reset/bound session afterward.
 if(hook_on){assert(at1_hse_owner_hooks::configure(ram.data(),ram.size(),true));owner_reset();
  set32(c.r[4],object);set32(c.r[5],0);set32(c.r[6],0);set32(c.r[31],0xdeadbeef);gen::unit_0009(c,123,0);assert(c.pc==0xdeadbeef);}
 for(unsigned x:{320u,321u,322u}){''')
    source=hooks.replace_once(source,'configure(x,x!=320);wrapper();assert', '''configure(x,x!=320);wrapper();
  assert(at1_hse_owner_hooks::take(receipt)==hook_on);
  if(hook_on){assert((receipt.owner_address==owner&&receipt.actor.address==object&&receipt.actor.epoch&&receipt.output_xyz==std::array<std::uint32_t,3>({x,224,100})));assert(!at1_hse_owner_hooks::take(receipt));}
  assert''')
    marker='std::cout<<"actual enclosing owner reset invalidates same-address HSE pair generation PASS\\n";'
    source=hooks.replace_once(source,marker,marker+'''
 assert(!at1_hse_owner_hooks::take(receipt));
 if(hook_on){
  const auto old=at1_hse_owner_hooks::session.current(object);assert(old.epoch);
  // Incomplete reset cannot authenticate the previous object's same address.
  set32(c.r[4],object);at1_hse_owner_hooks::reset_begin(c);assert(!at1_hse_owner_hooks::session.owns(old));
  set32(c.r[31],0x1234);at1_hse_owner_hooks::reset_complete(c);assert(!at1_hse_owner_hooks::session.current(object).epoch);
  // Reentrant or unclosed wrapper scopes cannot misattribute an inner receipt.
  owner_reset();set32(c.r[4],owner);set32(c.r[29],0x1f00000);at1_hse_owner_hooks::draw_begin(c);at1_hse_owner_hooks::draw_begin(c);
  assert(!at1_hse_owner_hooks::is_enabled()&&!at1_hse_owner_hooks::take(receipt));
  assert(at1_hse_owner_hooks::configure(ram.data(),ram.size(),true));owner_reset();
  // Live source drift disables and clears scopes, even if code is later restored.
  ram[0x125c00]^=1;assert(!at1_hse_owner_hooks::take(receipt)&&!at1_hse_owner_hooks::is_enabled());ram[0x125c00]^=1;
  assert(!at1_hse_owner_hooks::take(receipt));
 }
 std::cout<<"actual source hooks: mode="<<hook_on<<" source bytes and state preserved PASS\\n";
''')
    cpp=tmp_path/'owner-hooks.cpp';cpp.write_text(source);exe=tmp_path/'owner-hooks'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests/rendering/effects'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(exe)],check=True)
    for active in (False,True):
        env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'};env.pop('AT1_PRIVATE_HSE_HOOKS',None)
        if active:env['AT1_PRIVATE_HSE_HOOKS']='1'
        subprocess.run([str(exe),str(tmp_path/'B01_01INI.hse'),os.environ['AT1_ELF'],str(tmp_path),str(tmp_path)],check=True,env=env)
