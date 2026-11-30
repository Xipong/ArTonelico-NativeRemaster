"""Production transfers and CLUT consumers against ordered source-byte oracles."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]
RUNTIME = ROOT / 'upstream/runtime/runtime'
GPU = RUNTIME / 'src/gs/gpu'


def test_production_vram_coherence(tmp_path):
    binary = tmp_path / 'vram-coherence'
    sdk = Path(os.environ.get('AT1_WGPU_ROOT', ROOT / 'tests/vendor/wgpu-native'))
    flags = ['-std=c++20', '-O1', '-g', '-DPS2_GPU', '-ffp-contract=off', '-pthread',
             '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
             '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Wno-missing-field-initializers']
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    includes = [RUNTIME / 'src', RUNTIME / 'include', RUNTIME.parent / 'engine/include',
                ROOT / 'native', sdk / 'include']
    command = [*shlex.split(os.environ.get('CXX', 'g++')), *flags,
               *['-I' + str(path) for path in includes],
               str(Path(__file__).with_name('vram_coherence_cpu.cpp')), str(GPU / 'at1_hd_textures.cpp'),
               '-o', str(binary)]
    subprocess.run(command, check=True, timeout=180)
    env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
    for mode in (0, 1, 2):
        result = subprocess.run([str(binary)], env=env | {'PS2_GPU_SUBMIT_THREAD': str(mode)},
                                capture_output=True, text=True, timeout=60)
        assert result.returncode == 0, result.stdout + result.stderr
        assert 'inherited bytes PASS' in result.stdout
        print(result.stdout.strip())
