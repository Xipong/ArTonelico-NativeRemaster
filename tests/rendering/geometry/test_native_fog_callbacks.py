"""Exercise Qmap fog dispatch with the unmodified retail RGB filters."""
import hashlib
import os
from pathlib import Path
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]
RUNTIME = ROOT / 'upstream/runtime/runtime'
CALLBACKS = (0x135644, 0x13578c, 0x13584c, 0x1358a8,
             0x135958, 0x1359f4, 0x135ac0, 0x135b4c)


def test_native_fog_rgb_matches_retail_aot(tmp_path):
    generated = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not generated or not elf.is_file():
        pytest.skip('run_portable.py --aot supplies the verified retail AOT and ELF')
    sys.path.insert(0, str(ROOT / 'tools'))
    import resource_profile
    from aot_stage import source_block as block
    image = resource_profile.validate_elf(elf.read_bytes(), resource_profile.load_profile())
    assert hashlib.sha256(image.read(0x135644, 0x135bdc-0x135644)).hexdigest() == \
        'd08642a1ee32891a5885a71e5fdfbef7c67bf7a6333066e3eee3df903712d47f'
    original = (Path(generated) / 'unit_000D.cpp').read_text()
    body = block(original, 0x135644, 0x135bdc)
    assert hashlib.sha256(body.encode()).hexdigest() == \
        'a3010024ff89756c9d801d0fd7da566500a85c95d85f3317f7fc30d9dd2304a6'
    dispatch = ''.join(f'case 0x{pc:x}: goto L_{pc:08X};' for pc in CALLBACKS)
    (tmp_path / 'native_fog_original.inc').write_text(
        'static void original(ps2::Cpu &c) { using namespace ps2; switch(c.pc) {' +
        dispatch + 'default: std::abort();}\n' + body + '}\n')
    binary = tmp_path / 'native-fog-callbacks'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'clang++')), '-std=c++20', '-O1', '-g',
                    '-mavx2', '-ffp-contract=off', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-no-pie', '-Wall', '-Wextra', '-Werror',
                    '-Wno-unused-label', '-I'+str(RUNTIME / 'include'), '-I'+str(ROOT / 'native'),
                    '-I'+str(RUNTIME.parent / 'engine/include'), '-I'+str(tmp_path),
                    str(ROOT / 'tests/rendering/geometry/native_fog_callbacks_cpu.cpp'), '-o', str(binary)],
                   check=True, timeout=120)
    result = subprocess.run([str(binary), str(elf)], text=True, capture_output=True,
                            timeout=60, env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'all 8 source callbacks match' in result.stdout

