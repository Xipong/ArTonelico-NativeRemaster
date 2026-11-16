"""CPU-only production SPU2 + SoundPipe regressions. No audio device or game."""
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess

import pytest

P = Path(__file__).resolve().parents[1]
R = Path(os.environ.get('AT1_RUNTIME', P / 'upstream/runtime'))


def win(path):
    return subprocess.check_output(['wslpath', '-w', str(path)], text=True).strip()


@pytest.mark.parametrize('platform', ['linux', 'ubsan', 'windows'])
@pytest.mark.parametrize('consumer', ['spu2', 'stereo', 'upstream'])
def test_audio_cpu(platform, consumer):
    windows_compiler = os.environ.get('WINDOWS_CXX')
    if platform == 'windows' and not windows_compiler:
        pytest.skip('WINDOWS_CXX selects an existing Windows compiler and requires WSL interop')
    if platform == 'ubsan' and consumer == 'upstream':
        pytest.skip('upstream numerical/virtual-clock suite is covered by both optimized native targets')
    obj = Path(os.environ['AGENT_OBJ_DIR']) / (platform + '-' + consumer)
    obj.mkdir(exist_ok=True)
    out = Path(os.environ['AGENT_OUT_DIR']) / (platform + '-' + consumer + '.json')
    source = P / 'tests' / ('audio_spu2_cpu.cpp' if consumer == 'spu2' else 'audio_stereo_cpu.cpp')
    production = R / ('runtime/src/iop/spu2.cpp' if consumer == 'spu2' else 'host/stretch.cpp')
    bound = [source, production, Path(__file__).resolve()]
    if consumer != 'spu2':
        bound += [R / 'host/stretch.hpp', R / 'tests/stretch_test.cpp']
    else:
        bound += [R / 'runtime/src/iop/spu2.hpp', R / 'runtime/include/ps2/state.hpp',
                  R / 'runtime/src/iop/native_adpcm.hpp', R / 'runtime/src/iop/native_pcm.hpp']
    hashes = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in bound}
    receipt = {'scope': 'synthetic CPU-only actual audio consumer; no game, SDL, audio device or GPU',
               'platform': platform, 'consumer': consumer, 'sources': hashes, 'commands': [], 'status': 'started'}
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}

    def run(cmd):
        p = subprocess.run(list(map(str, cmd)), env=env, capture_output=True, text=True, timeout=240)
        receipt['commands'].append({'argv': list(map(str, cmd)), 'exit': p.returncode,
                                    'stdout': p.stdout, 'stderr': p.stderr})
        assert p.returncode == 0, p.stdout + p.stderr
        return p

    try:
        includes = [R / 'runtime/src', R / 'runtime/include', R / 'host', R / 'tests']
        if platform == 'windows':
            windows_python = os.environ.get('WINDOWS_PYTHON') or shutil.which('python.exe')
            assert windows_python, 'WINDOWS_PYTHON or python.exe on PATH is required for Windows interop'
            exe = obj / 'audio.exe'
            env['TEMP'] = env['TMP'] = win(obj)
            env['WSLENV'] = ':'.join([s for s in env.get('WSLENV', '').split(':') if s and s.split('/')[0] not in {'TEMP', 'TMP'}] + ['TEMP', 'TMP'])
            run([windows_compiler,
                 '-std=c++20', '-O2', '-static', '-Wall', '-Wextra', '-Werror',
                 *['-I' + win(p) for p in includes], win(source), win(production), '-o', win(exe)])
            exe.chmod(0o700)
            code = ('import os,subprocess,sys; e={k:v for k,v in os.environ.items() if not k.startswith("PS2_")}; '
                    'p=subprocess.run(sys.argv[1:],env=e,capture_output=True,text=True,creationflags=0x08000000); '
                    'print(p.stdout,end="");print(p.stderr,end="",file=sys.stderr);sys.exit(p.returncode)')
            cmd = [windows_python, '-B', '-c', code, win(exe)]
        else:
            exe = obj / 'audio'
            flags = ['-fsanitize=undefined', '-fno-sanitize-recover=all'] if platform == 'ubsan' else []
            compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
            assert compiler, 'a host C++20 compiler is required'
            run([*compiler, '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-pthread', *flags,
                 *['-I' + str(p) for p in includes], source, production, '-o', exe])
            cmd = [exe]
        if consumer == 'upstream':
            cmd += ['--upstream']
        run(cmd)
        assert hashes == {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in bound}, 'source drift during CPU verification'
        receipt['status'] = 'passed'
    except Exception as exc:
        receipt['status'] = 'failed'
        receipt['error'] = str(exc)
        raise
    finally:
        out.write_text(json.dumps(receipt, indent=2) + '\n')
