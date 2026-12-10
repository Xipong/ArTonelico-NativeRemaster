"""Exercise retail list alignment and geometry with the generated desktop producers."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_generic_widescreen(request, tmp_path, monkeypatch):
    if elf := os.environ.get('AT1_RETAIL_ELF'):
        monkeypatch.setenv('AT1_ELF', elf)
    if generated := os.environ.get('AT1_GENERATED_DIR'):
        monkeypatch.setenv('AT1_WIDE_GENERATED', generated)
    wide_stage = request.getfixturevalue('wide_stage')
    elf = Path(os.environ['AT1_ELF'])

    # Compile complete units. A call into an unrelated, unlinked guest routine
    # fails at runtime; there are no substitutes for the menu or text draw paths.
    runtime = ROOT / 'upstream/runtime'
    includes = [wide_stage, ROOT / 'native', runtime / 'engine/include',
                Path(os.environ.get('AT1_RUNTIME_INCLUDE', runtime / 'runtime/include'))]
    compiler = [*shlex.split(os.environ.get('CXX', 'clang++')), '-std=c++20',
                *('-I' + str(path) for path in includes)]
    library = tmp_path / 'retail-menu.so'
    subprocess.run([*compiler, '-O0', '-fPIC', '-shared', '-ffp-contract=off',
                    wide_stage / 'unit_0005.cpp', wide_stage / 'unit_0006.cpp',
                    '-o', library], check=True, timeout=120)
    exe = tmp_path / 'geometry'
    subprocess.run([*compiler, '-O1', '-ffunction-sections', '-fdata-sections',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    Path(__file__).with_name('generic_widescreen_cpu.cpp'),
                    ROOT / 'native/at1_widescreen.cpp', library,
                    '-Wl,--allow-shlib-undefined', '-Wl,--gc-sections', '-o', exe],
                   check=True, timeout=120)
    subprocess.run([exe, elf], check=True, timeout=60,
                   env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})


if __name__ == '__main__':
    import pytest
    raise SystemExit(pytest.main([__file__]))
