"""CPU-only production SPU2 + SoundPipe regressions; optional private retail ADX."""
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess

import pytest

P = Path(__file__).resolve().parents[1]
R = Path(os.environ.get('AT1_RUNTIME', P / 'upstream/runtime'))
RETAIL_TRANSITION_MEMBER = 60


def win(path):
    return subprocess.check_output(['wslpath', '-w', str(path)], text=True).strip()


def retail_transition_prefix(pak):
    from test_native_adx_real_disc import subdirectory  # provides the checkout's tools path
    from extract_native_audio_modules import PakReader, root_files, ELF_SHA256, ISO_BYTES, ISO_SHA256  # pyright: ignore[reportMissingImports]

    reader = PakReader(pak)
    try:
        assert (reader.logical_bytes, reader.source_sha256) == (ISO_BYTES, ISO_SHA256)
        root = root_files(reader)
        boot, boot_size, directory = root['SLPS_256.04']
        assert not directory and boot_size == 9974324
        assert hashlib.sha256(reader.read(boot, boot_size)).hexdigest() == ELF_SHA256
        sound = subdirectory(reader, root['SOUND'])
        stream = subdirectory(reader, sound['STREAM'])
        base, size, directory = stream['STREAM.AFS']
        assert not directory and reader.read(base, 8) == b'AFS\0' + struct.pack('<I', 121)
        offset, length = struct.unpack('<II', reader.read(base + 8 + RETAIL_TRANSITION_MEMBER * 8, 8))
        assert 8 + 121 * 8 <= offset <= size and 40 <= length <= size - offset
        header = reader.read(base + offset, 40)
        assert header[:2] == b'\x80\0' and header[4:8] == bytes([3, 18, 4, 2])
        assert struct.unpack_from('>I', header, 8)[0] == 48000 and header[16:20] == b'\x01\xf4\x04\0'
        start = struct.unpack_from('>H', header, 2)[0] + 4
        frames = 8192 + 3200
        assert struct.unpack_from('>I', header, 12)[0] >= frames
        count = (frames // 32) * 36
        assert 40 <= start <= length - count and reader.read(base + offset + start - 6, 6) == b'(c)CRI'
        return header[24:32] + reader.read(base + offset + start, count)
    finally:
        reader.close()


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
        bound += [R / 'host/stretch.hpp', R / 'tests/stretch_test.cpp', P / 'native/at1_audio_codec.hpp']
    else:
        bound += [R / 'runtime/src/iop/spu2.hpp', R / 'runtime/include/ps2/state.hpp',
                  R / 'runtime/src/iop/native_adpcm.hpp', R / 'runtime/src/iop/native_pcm.hpp']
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
        includes = [P / 'native', R / 'runtime/src', R / 'runtime/include', R / 'host', R / 'tests']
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
        if consumer == 'stereo' and os.environ.get('AT1_DISC_PAK'):
            private_input = obj / 'stream-prefix.private'
            prefix = retail_transition_prefix(Path(os.environ['AT1_DISC_PAK']))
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
