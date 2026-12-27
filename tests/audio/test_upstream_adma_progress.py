"""CRI stereo playback and DMA completion regression using production IOP clock, DMA and SPU2."""
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
from native_fixture_build import core_includes, runtime_core


def test_upstream_adma_progress(tmp_path):
    project = Path(__file__).resolve().parents[2]
    runtime = Path(os.environ.get('AT1_RUNTIME', project / 'upstream/runtime'))
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
    assert compiler, 'C++20 compiler required'
    sources = [runtime / 'tests/adma_progress.cpp', project / 'tests/audio/upstream_adma_stubs.cpp']
    sources += [runtime / ('runtime/src/iop/' + name + '.cpp') for name in ('hw', 'spu2', 'kernel')]
    shared = runtime_core() / 'runtime'
    sources.append(shared / 'src/iop/cpu.cpp')
    bound = sources + list((runtime / 'runtime/include').rglob('*.hpp')) + list((runtime / 'runtime/src/iop').glob('*.hpp'))
    bound += [*shared.glob('include/ps2/*.hpp'), *shared.glob('src/iop/*.hpp')]
    hashes = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in bound}
    exe = tmp_path / 'adma-progress'
    flags = ['-fsanitize=undefined', '-fno-sanitize-recover=all'] if os.environ.get('AT1_AUDIO_SANITIZE') else []
    command = [*compiler, '-std=c++20', '-O1', '-ffunction-sections', '-fdata-sections', *flags,
               '-I' + str(runtime / 'runtime/include'), '-I' + str(runtime / 'runtime/src'),
               *('-I' + str(path) for path in core_includes()), *map(str, sources), '-Wl,--gc-sections', '-o', str(exe)]
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    subprocess.run(command, check=True, capture_output=True, text=True, timeout=180, env=env)
    result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60, env=env)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'adma progress: 0 failed' in result.stdout
    assert hashes == {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in bound}, 'source drift'
    (tmp_path / 'adma-progress.json').write_text(json.dumps({'scope': 'synthetic production IOP clock/DMA/SPU2; unrelated HLE/peripherals stubbed; no game/device', 'sources': hashes, 'command': command, 'stdout': result.stdout, 'status': 'passed'}, indent=2) + '\n')
