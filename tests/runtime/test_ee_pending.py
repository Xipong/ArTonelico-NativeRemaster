"""Production EE enable/syscall/INTC/DMAC regression without game data."""
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess


def test_ee_pending(tmp_path):
    project = Path(__file__).resolve().parents[2]
    runtime = Path(os.environ.get('AT1_RUNTIME', project / 'upstream/runtime'))
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
    assert compiler, 'C++20 compiler required'
    sources = [runtime / 'tests/ei_pending.cpp', project / 'tests/runtime/ee_pending_stubs.cpp']
    sources += [runtime / ('runtime/src/' + name + '.cpp') for name in ('hw', 'kernel', 'system')]
    seam = project / 'tests/ee_pending_gcc.hpp'
    bound = sources + [seam, Path(__file__)] + list((runtime / 'runtime/include').rglob('*.hpp'))
    bound += list((runtime / 'runtime/src').rglob('*.hpp')) + [runtime / 'runtime/src/quick_keys.inc']
    bound += sorted((project / 'native').glob('*.hpp'))
    hashes = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in bound}
    exe = tmp_path / 'ee-pending'
    flags = ['-fsanitize=undefined', '-fno-sanitize-recover=all'] if os.environ.get('AT1_EE_SANITIZE') else []
    command = [*compiler, '-std=c++20', '-O0', '-ffunction-sections', '-fdata-sections', *flags,
               '-include', str(seam), '-I' + str(runtime / 'runtime/include'),
               '-I' + str(project / 'native'), '-I' + str(runtime / 'engine/include'), '-I' + str(runtime / 'runtime/src'),
               *map(str, sources), '-Wl,--gc-sections', '-o', str(exe)]
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    compiled = subprocess.run(command, capture_output=True, text=True, timeout=180, env=env)
    assert compiled.returncode == 0, compiled.stdout + compiled.stderr
    result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60, env=env)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'ei pending: 0 failed' in result.stdout
    assert hashes == {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in bound}, 'source drift'
    (tmp_path / 'ee-pending.json').write_text(json.dumps({'scope': 'production EE kernel, hardware interrupt registers, system contexts; sentinel handlers; peripheral/guest dispatch fixture boundaries; no game', 'sources': hashes, 'command': command, 'stdout': result.stdout, 'status': 'passed'}, indent=2) + '\n')
