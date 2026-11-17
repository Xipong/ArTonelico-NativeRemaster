"""Private original sequence update and draw, bounded fixture scheduling only."""
import os,subprocess
from pathlib import Path
from test_native_animation_timing import source_unit
from test_native_hse_state import test_hse_state as prepare_state,ROOT

def test_real_sequence_source(tmp_path):
    prepare_state(tmp_path)
    source=(tmp_path/'state.cpp').read_text().split('// Private-input source-state fixture;')[0]
    old='void unit_00B2(Cpu&,unsigned,unsigned){throw std::runtime_error("unsupported rotation");}'
    assert old in source;source=source.replace(old,'void unit_00B2(Cpu&,unsigned,unsigned);void unit_00B3(Cpu&,unsigned,unsigned);')
    source+='namespace gen {\n'
    source+=source_unit(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/'unit_00B2.cpp','00B2',0x3cae98,0x3cb018,'df4c8c80bb944abe2ae1a6a7b90b7f4fc9ee41cb51f75d1d32860128653da5a4').replace('void unit_00B2(', 'void trig(')
    source+=source_unit(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/'unit_00B3.cpp','00B3',0x3cdec0,0x3ce258,'d497e16afc9d049aebd42c36905e17151dbf7bae3223eabd44a0c43da7f6c18d').replace('void unit_00B3(', 'void remainder(')
    source+=source_unit(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/'unit_00B3.cpp','00B3',0x3cf198,0x3cf2e8,'b6c0e169a680ff28814c281748e2e11e0ff29f141511e551de73e98a469c292e').replace('void unit_00B3(', 'void cos_kernel(')
    source+=source_unit(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/'unit_00B3.cpp','00B3',0x3cfb08,0x3cfc00,'4c532e84d571ab565878998e9f10220b96bec73a29b7a2a58f74acaf77db392a').replace('void unit_00B3(', 'void sin_kernel(')
    source+='void unit_00B2(Cpu&c,unsigned e,unsigned d){trig(c,e,d);}void unit_00B3(Cpu&c,unsigned e,unsigned d){if(e==171)remainder(c,e,d);else if(e==327)cos_kernel(c,e,d);else if(e==362)sin_kernel(c,e,d);else throw std::runtime_error("uncovered trig reduction");}\n}\n'
    source+=(ROOT/'tests/native_hse_sequence.cpp').read_text()
    cpp=tmp_path/'sequence.cpp';cpp.write_text(source);exe=tmp_path/'sequence'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe),str(tmp_path/'B01_01INI.hse'),os.environ['AT1_ELF'],str(tmp_path),str(tmp_path)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
