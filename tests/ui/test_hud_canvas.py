"""Pure original-HUD geometry, material conversion and atomic renderer admission."""
from pathlib import Path
import os
import shlex
import subprocess

ROOT=Path(__file__).resolve().parents[2]

def build_hud_canvas(tmp_path):
    binary=tmp_path/'hud-canvas'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g',
        '-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
        '-I'+str(ROOT/'upstream/runtime/runtime/src'),
        str(ROOT/'tests/ui/hud_canvas_cpu.cpp'),'-o',str(binary)],check=True,timeout=120)
    return binary

def test_hud_canvas_cpu(tmp_path):
    binary=build_hud_canvas(tmp_path)
    subprocess.run([str(binary)],check=True,timeout=30,
        env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))

def test_hud_unchanged_source_integration(tmp_path):
    binary=build_hud_canvas(tmp_path)
    subprocess.run([str(binary),'source-integration'],check=True,timeout=30,
        env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))

def test_hud_canvas_source_ownership():
    for name in ('at1_hud_canvas.hpp','at1_ui_canvas.hpp'):
        assert (ROOT/'native'/name).is_file()
        assert not (ROOT/'upstream/runtime/runtime/include'/name).exists()
