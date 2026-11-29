"""Actual enclosing object reset reaches the HSE generation boundary."""
import os,subprocess
from pathlib import Path
from test_native_hse_wrapper import test_hse_wrapper as prepare_wrapper,replace_once,ROOT,source_unit

def test_hse_owner_lifecycle(tmp_path):
    prepare_wrapper(tmp_path)
    source=(tmp_path/'wrapper.cpp').read_text()
    marker='// Private-input source-state fixture;'
    assert source.count(marker)==1
    source,main=source.split(marker)
    source=replace_once(source,'if(e==119||e==123||e==126)','if(e==119||e==121||e==123||e==126)')
    source+='namespace gen {\nvoid unit_000E(Cpu&,unsigned,unsigned);void unit_003A(Cpu&,unsigned,unsigned);\n'
    spans=[('000E',0x138348,0x138374,'9c711376c1bde220644c1839a0e6c7876b9bd7e15de1c7653a37e2915bc4d901'),('003A',0x1ebee4,0x1ebf94,'2791c4eaf7e96fa47cb0d3f2860ff773bf5b2b33e59634b915fbf001d43192d6'),('0036',0x1da948,0x1daa78,'67f54fb4f0d034898663cf3cae08d331681ade4ac0bf64eaa4054113b3bcb774')]
    for unit,a,b,digest in spans:
        body=source_unit(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/f'unit_{unit}.cpp',unit,a,b,digest)
        if unit=='0036':body=replace_once(body,'void unit_0036(','void owner_initialize(')
        source+=body
    source+='}\n'+marker
    needle=' set32(c.r[4],object);set32(c.r[31],0xdeadbeef);gen::unit_0009(c,119,0);assert(c.pc==0xdeadbeef);'
    replacement=''' auto owner_reset=[&](){
  const auto generation=gen::actor_generation;
  st32(object-16+256,0x14000);st32(object-16+180,0x15000);
  set32(c.r[4],object-16);set32(c.r[31],0xdeadbeef);c.budget=10000000;
  gen::owner_initialize(c,0,0);
  assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000&&gen::actor_generation==generation+1);
  assert(ld32(object-16+256)==0&&ld32(object-16+180)==0&&ld32(object-16+176)==0);
  assert(ld32(object+4)==2&&(ld64(object+144)&(1ull<<37))!=0);
  for(unsigned i=0;i<20;++i)assert(ld16(object-16+272+i*80)==65535);
 };
 owner_reset();'''
    # Exact entry selected from private generated dispatcher, not a guessed index.
    raw=(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/'unit_0036.cpp').read_text()
    import re
    entries=re.findall(r'case (\d+)u: goto L_001DA948;',raw);assert len(entries)==1
    replacement=replacement.replace('owner_initialize(c,0,0)',f'owner_initialize(c,{entries[0]},0)')
    main=replace_once(main,needle,replacement)
    # Prove same-address reinitialization invalidates the already-admitted pair.
    end='\n}\n';assert main.endswith(end)
    main=main[:-len(end)]+'''
 const auto prior=gen::actor_generation;owner_reset();assert(gen::actor_generation==prior+1);
 auto reused=frame(2);reused.source_tick=3;reused.source_time_ns=4000000;reused.presented_frame=3;
 assert(!full.push(std::move(reused)));Bytes untouched{1,2,3};assert(!full.sample(3000000,untouched)&&untouched==Bytes({1,2,3}));
 std::cout<<"actual enclosing owner reset invalidates same-address HSE pair generation PASS\\n";
}\n'''
    cpp=tmp_path/'owner-lifecycle.cpp';cpp.write_text(source+main);exe=tmp_path/'owner-lifecycle'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests/rendering/effects'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe),str(tmp_path/'B01_01INI.hse'),os.environ['AT1_ELF'],str(tmp_path),str(tmp_path)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
