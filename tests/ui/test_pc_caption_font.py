"""Exact PC atlas contour conversion and ownership checks."""
from pathlib import Path
import os, subprocess, tempfile
ROOT=Path(__file__).resolve().parents[2]
def test_pc_caption_font():
    with tempfile.TemporaryDirectory() as d:
        exe=Path(d)/'font'
        subprocess.run(['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),str(ROOT/'tests/ui/pc_caption_font_cpu.cpp'),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
if __name__=='__main__':test_pc_caption_font()

def test_high_atlas_memory_and_ownership(tmp_path):
    exe=tmp_path/'high'
    subprocess.run(['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),str(ROOT/'tests/ui/native_ui_high_cpu.cpp'),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
