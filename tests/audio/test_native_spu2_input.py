"""Tiny contract for consumed SPU2 ADMA mixing. No game, assets or device."""
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess

P = Path(__file__).resolve().parents[2]
R = Path(os.environ.get('AT1_RUNTIME', P / 'upstream/runtime'))


def test_native_spu2_input():
    obj = Path(os.environ['AGENT_OBJ_DIR']) / 'spu2-input'
    obj.mkdir(exist_ok=True)
    output = Path(os.environ['AGENT_OUT_DIR']) / 'spu2-input.json'
    source = P / 'tests/audio/native_spu2_input_cpu.cpp'
    bound = [source, Path(__file__).resolve(), R / 'runtime/src/iop/spu2.cpp',
             R / 'runtime/src/iop/native_adpcm.hpp', R / 'runtime/src/iop/native_pcm.hpp',
             R / 'runtime/src/iop/spu2.hpp', R / 'runtime/src/iop/kernel.hpp',
             R / 'runtime/src/iop/iop.hpp', R / 'runtime/include/ps2/state.hpp']
    hashes = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in bound}
    receipt = {'scope': 'synthetic production ADMA input mixing, scalar oracle and public DMA/tick/sink/state; no game/device',
               'sources': hashes, 'commands': [], 'status': 'started'}
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')

    def run(cmd):
        result = subprocess.run(list(map(str, cmd)), env=env, capture_output=True, text=True, timeout=120)
        receipt['commands'].append({'argv': list(map(str, cmd)), 'exit': result.returncode,
                                    'stdout': result.stdout, 'stderr': result.stderr})
        assert result.returncode == 0, result.stdout + result.stderr
        return result

    try:
        assert compiler, 'an existing C++20 compiler is required'
        exe = obj / 'input-contract'
        flags = ['-fsanitize=undefined', '-fno-sanitize-recover=all'] if os.environ.get('AT1_SPU2_INPUT_SANITIZE') else []
        run([*compiler, '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', *flags,
             '-I' + str(R / 'runtime/src'), '-I' + str(R / 'runtime/include'), source, '-o', exe])
        run([exe])
        assert hashes == {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in bound}, 'source drift'
        receipt['status'] = 'passed'
    except Exception as exc:
        receipt['status'] = 'failed'
        receipt['error'] = str(exc)
        raise
    finally:
        output.write_text(json.dumps(receipt, indent=2) + '\n')
