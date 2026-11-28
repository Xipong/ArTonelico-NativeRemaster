"""Actual run_guest + dispatch, synthetic modules; no game bytes or full kernel simulation."""
from pathlib import Path
import os
import shutil
import subprocess


def function(text, signature):
    assert text.count(signature) == 1
    start = text.index(signature)
    opening = text.index('{', start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]


def test_guest_base_restore(tmp_path):
    root = Path(__file__).resolve().parents[2]
    runtime = root / 'upstream/runtime/runtime'
    kernel = (runtime / 'src/kernel.cpp').read_text()
    system = (runtime / 'src/system.cpp').read_text()
    (tmp_path / 'run_guest.inc').write_text(function(kernel, 'std::uint32_t run_guest(Cpu &c,'))
    (tmp_path / 'context.inc').write_text(function(system, 'void save_context(const Cpu &c,') + '\n' + function(system, 'void load_context(Cpu &c,'))
    exe = tmp_path / 'guest-base'
    subprocess.run([os.environ.get('CXX') or shutil.which('g++'), '-std=c++20', '-O0', '-g',
                    '-fsanitize=undefined', '-fno-sanitize-recover=all',
                    '-include', str(root / 'tests/ee_pending_gcc.hpp'),
                    '-I'+str(runtime / 'include'), '-I'+str(root / 'native'), '-I'+str(tmp_path),
                    str(root / 'tests/runtime/guest_base_restore.cpp'), str(runtime / 'src/dispatch.cpp'),
                    '-o', str(exe)], check=True, text=True, timeout=120)
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    subprocess.run([str(exe)], check=True, capture_output=True, text=True, env=env)
