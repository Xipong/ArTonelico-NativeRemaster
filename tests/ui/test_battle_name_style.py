"""Battle name palette, baseline, exact area/transpose sampling and editable captions."""
from pathlib import Path
import os, subprocess, tempfile
ROOT=Path(__file__).resolve().parents[2]
def test_battle_name_style():
    with tempfile.TemporaryDirectory() as d:
        exe=Path(d)/'battle-names'
        subprocess.run(['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),str(ROOT/'tests/ui/battle_name_style_cpu.cpp'),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
if __name__=='__main__':test_battle_name_style()

