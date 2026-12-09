"""Real dispatcher/module rematching after FlushCache and iFlushCache."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess


def test_ee_icache(tmp_path):
    project = Path(__file__).resolve().parents[2]
    runtime = Path(os.environ.get('AT1_RUNTIME', project / 'upstream/runtime'))
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
    assert compiler
    exe = tmp_path / 'ee-icache'
    sources = [project / 'tests/runtime/ee_icache_stubs.cpp', runtime / 'tests/ee_icache.cpp']
    sources += [runtime / ('runtime/src/' + n + '.cpp') for n in ('hw', 'kernel', 'system', 'dispatch', 'graphics_sync')]
    flags = ['-fsanitize=undefined', '-fno-sanitize-recover=all'] if os.environ.get('AT1_EE_SANITIZE') else []
    compiled = subprocess.run([*compiler, '-std=c++20', '-O0', '-ffunction-sections', '-fdata-sections', *flags,
                    '-include', str(project / 'tests/ee_pending_gcc.hpp'),
                    '-I' + str(runtime / 'runtime/include'), '-I' + str(project / 'native'), '-I' + str(runtime / 'engine/include'),
                    '-I' + str(runtime / 'runtime/src'),
                    *map(str, sources), '-Wl,--gc-sections', '-o', str(exe)],
                   capture_output=True, text=True, timeout=180)
    assert compiled.returncode == 0, compiled.stdout + compiled.stderr
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    for number in (0x64, 0x68, -0x68):
        for mode in range(4):
            result = subprocess.run([str(exe), str(mode), str(number)], env=env,
                                    capture_output=True, text=True, timeout=60)
            assert result.returncode == 0, result.stdout + result.stderr
            assert 'PASS, image reselected and unmatched code rejected' in result.stdout
