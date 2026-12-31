"""CPU-only production SPU2 + SoundPipe regressions; optional private retail ADX."""
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import sys

import pytest

P = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(P / 'tools'))
from windows_toolchain import windows_env, winpath as win
R = Path(os.environ.get('AT1_RUNTIME', P / 'upstream/runtime'))
RETAIL_TRANSITION_MEMBER = 60


def retail_transition_prefix(game_data):
    from retail_tracks import retail_tracks

    track = retail_tracks(game_data)[RETAIL_TRANSITION_MEMBER]
    length = track.stat().st_size
    with track.open('rb') as stream:
        header = stream.read(40)
        assert header[:2] == b'\x80\0' and header[4:8] == bytes([3, 18, 4, 2])
        assert struct.unpack_from('>I', header, 8)[0] == 48000 and header[16:20] == b'\x01\xf4\x04\0'
        start = struct.unpack_from('>H', header, 2)[0] + 4
        frames = 8192 + 3200
        assert struct.unpack_from('>I', header, 12)[0] >= frames
        count = (frames // 32) * 36
        assert 40 <= start <= length - count
        stream.seek(start - 6)
        assert stream.read(6) == b'(c)CRI'
        return header[24:32] + stream.read(count)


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
    production = R / ('core/runtime/src/iop/spu2.cpp' if consumer == 'spu2' else 'core/host/stretch.cpp')
    sources = [source, production]
    if consumer != 'spu2':
        sources.append(R / 'core/tests/stretch_fixture.cpp')
    bound = [*sources, Path(__file__).resolve()]
    if consumer != 'spu2':
        bound += [R / 'core/host/stretch.hpp', R / 'core/tests/stretch_test.cpp', R / 'core/tests/stretch_fixture.hpp',
                  R / 'core/host/window/audio_state.hpp', R / 'core/host/audio_output_device.hpp',
                  R / 'core/runtime/include/ps2/audio_codec.hpp']
    else:
        bound += [R / 'core/runtime/src/iop/spu2.hpp', R / 'core/runtime/src/iop/spu2_state.hpp',
                  P / 'tests/audio/spu2_clock_fixture.hpp', R / 'core/runtime/src/iop/iop_hw.hpp',
                  R / 'core/runtime/include/ps2/state_stream.hpp', R / 'runtime/include/ps2/state.hpp',
                  R / 'core/runtime/src/iop/native_adpcm.hpp', R / 'core/runtime/src/iop/native_pcm.hpp',
                  R / 'core/runtime/include/ps2/pcm_sample.hpp']
    hashes = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in bound}
    receipt = {'scope': 'CPU-only actual audio consumer; no game, SDL, audio device or GPU',
               'platform': platform, 'consumer': consumer, 'sources': hashes, 'commands': [], 'status': 'started'}
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}

    def run(cmd):
        p = subprocess.run(list(map(str, cmd)), env=env, capture_output=True, text=True, timeout=240)
        receipt['commands'].append({'argv': list(map(str, cmd)), 'exit': p.returncode,
                                    'stdout': p.stdout, 'stderr': p.stderr})
        assert p.returncode == 0, p.stdout + p.stderr
        return p

    try:
        includes = [P / 'native', R / 'runtime/src', R / 'runtime/include', R / 'host', R / 'core/tests',
                    R / 'core/host', R / 'core/runtime/include', R / 'core/runtime/src', R / 'core/runtime/src/iop']
        if platform == 'windows':
            windows_python = os.environ.get('WINDOWS_PYTHON') or shutil.which('python.exe')
            assert windows_python, 'WINDOWS_PYTHON or python.exe on PATH is required for Windows interop'
            exe = obj / 'audio.exe'
            env = windows_env(obj, env)
            run([windows_compiler,
                 '-std=c++20', '-O2', '-static', '-Wall', '-Wextra', '-Werror',
                 *['-I' + win(p) for p in includes], *map(win, sources), '-o', win(exe)])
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
                 *['-I' + str(p) for p in includes], *sources, '-o', exe])
            cmd = [exe]
        if consumer == 'upstream':
            cmd += ['--upstream']
        if consumer == 'stereo' and os.environ.get('AT1_INSTALLED_TEST_DATA'):
            private_input = obj / 'stream-prefix.private'
            prefix = retail_transition_prefix(Path(os.environ['AT1_INSTALLED_TEST_DATA']))
            private_input.write_bytes(prefix)
            receipt['retail_adx'] = {'member': RETAIL_TRANSITION_MEMBER, 'prefix_sha256': hashlib.sha256(prefix).hexdigest()}
            run(cmd + ['--retail-transition', win(private_input) if platform == 'windows' else private_input])
        run(cmd)
        assert hashes == {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in bound}, 'source drift during CPU verification'
        receipt['status'] = 'passed'
    except Exception as exc:
        receipt['status'] = 'failed'
        receipt['error'] = str(exc)
        raise
    finally:
        out.write_text(json.dumps(receipt, indent=2) + '\n')
