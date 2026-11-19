"""Raw source endpoint admission in the actual caption implementation."""
from pathlib import Path
import os
import shlex
import subprocess

ROOT=Path(__file__).resolve().parents[1]


def test_caption_rejects_legacy_wide_packet_endpoints(tmp_path):
    binary=tmp_path/'caption-source-bounds'
    result=subprocess.run([*shlex.split(os.environ.get('CXX','g++')), '-std=c++20','-O1','-g',
        '-Wall','-Wextra','-Werror','-ffunction-sections','-fdata-sections',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
        str(ROOT/'tests/caption_source_bounds_cpu.cpp'),'-Wl,--gc-sections','-o',str(binary)],
        capture_output=True,text=True,timeout=90)
    assert result.returncode==0,result.stdout+result.stderr
    result=subprocess.run([str(binary)],capture_output=True,text=True,timeout=30,
        env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert result.returncode==0,result.stdout+result.stderr
    assert 'PASS raw caption endpoint gate rejects legacy wide packets' in result.stdout
    assert (ROOT/'native/at1_texture_labels.cpp').read_bytes()==(ROOT/'upstream/runtime/runtime/src/at1_texture_labels.cpp').read_bytes()
