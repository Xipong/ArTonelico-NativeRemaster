"""Pure client-coordinate mapping parity; no game or render execution."""
from pathlib import Path
import os,shlex,subprocess
ROOT=Path(__file__).resolve().parents[2]
def test_original_fit_mapping_parity(tmp_path):
    exe=tmp_path/'coordinates'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                    '-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
                    '-I'+str(ROOT/'native'),str(ROOT/'tests/input/native_input_coordinates.cpp'),'-o',str(exe)],
                   check=True,timeout=30)
    result=subprocess.run([str(exe)],check=True,capture_output=True,text=True,timeout=15,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
    assert 'coordinate parity PASS 216562' in result.stdout

def test_isolated_standard_only_header(tmp_path):
    import shutil
    shutil.copyfile(ROOT/'upstream/runtime/host/native_input_coordinates.hpp',tmp_path/'native_input_coordinates.hpp')
    source=tmp_path/'isolated.cpp';source.write_text('#include "native_input_coordinates.hpp"\nint main(){int x=0,y=0;return !(desktop_input::normalize_pointer({0,0,2,2},1,1,x,y)&&x==32768&&y==32768);}\n')
    exe=tmp_path/'isolated'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-Wall','-Wextra','-Werror',str(source),'-o',str(exe)],cwd=tmp_path,check=True,timeout=30)
    subprocess.run([str(exe)],check=True,timeout=10)
