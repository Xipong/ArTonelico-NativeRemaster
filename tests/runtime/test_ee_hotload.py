"""Actual public save/load paths must retire cached native-image matches."""
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess


def test_ee_hotload(tmp_path):
    project = Path(__file__).resolve().parents[2]
    runtime = Path(os.environ.get('AT1_RUNTIME', project / 'upstream/runtime'))
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
    assert compiler
    exe = tmp_path / 'ee-hotload'
    sources = [project / 'tests/ee_hotload.cpp', project / 'tests/ee_hotload_stubs.cpp']
    sources += [runtime / ('runtime/src/' + n + '.cpp') for n in ('hw', 'kernel', 'system', 'dispatch', 'os', 'graphics_sync')]
    sources += [runtime / 'runtime/src/render/queue.cpp']
    seam = project / 'tests/ee_pending_gcc.hpp'
    bound = sources + [seam, Path(__file__), runtime / 'host/desktop_pointer.hpp']
    bound += list((runtime / 'runtime/include').rglob('*.hpp')) + list((runtime / 'runtime/src').rglob('*.hpp'))
    bound += list((project / 'native').glob('*.hpp'))
    bound += list((runtime / 'engine/include').rglob('*.hpp'))
    bound += [runtime / 'runtime/src/quick_keys.inc']
    # Preserve legacy runtime fixtures; bind the new adjacent dependency only
    # when this selected transport actually includes the extracted protocol.
    if '#include "native_input_protocol.hpp"' in (runtime / 'host/desktop_pointer.hpp').read_text():
        protocol=runtime / 'host/native_input_protocol.hpp'
        bound.append(protocol)
        if '#include "../runtime/include/native_input_geometry.hpp"' in protocol.read_text():
            bound.append(runtime / 'runtime/include/native_input_geometry.hpp')
    hashes = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in bound}
    flags = ['-fsanitize=undefined', '-fno-sanitize-recover=all'] if os.environ.get('AT1_EE_SANITIZE') else []
    command = [*compiler, '-std=c++20', '-O0', '-ffunction-sections', '-fdata-sections', *flags,
               '-include', str(seam), '-I' + str(runtime / 'host'),
               '-I' + str(runtime / 'engine/include'),
               '-I' + str(runtime / 'runtime/include'), '-I' + str(project / 'native'), '-I' + str(runtime / 'runtime/src'),
               *map(str, sources), '-Wl,--gc-sections', '-o', str(exe)]
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    build = subprocess.run(command, env=env, capture_output=True, text=True, timeout=360)
    assert build.returncode == 0, build.stdout + build.stderr
    result = subprocess.run([str(exe), str(tmp_path / 'synthetic.state')], env=env,
                            capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'hot-load cache: 0 failed' in result.stdout
    assert hashes == {str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in bound}, 'source drift'
    (tmp_path / 'ee-hotload.json').write_text(json.dumps({'scope':'public save/load and actual EE RAM/CPU, kernel, hardware state, dispatcher; unrelated devices/native features explicitly disabled by fixture; no game', 'sources':hashes,'command':command,'stdout':result.stdout,'stderr':result.stderr,'status':'passed'},indent=2)+'\n')
