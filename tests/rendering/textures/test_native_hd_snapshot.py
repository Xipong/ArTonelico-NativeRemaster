"""Owned original/DDS materials through the real native image Consumer."""
import os
from pathlib import Path
from native_fixture_build import ROOT, SECTIONS, WARNINGS, NativeProgram, run_native


def test_original_and_selected_texture_snapshots(tmp_path):
    runtime = Path(os.environ.get('AT1_RUNTIME_ROOT', ROOT / 'upstream/runtime'))
    gpu = runtime / 'runtime/src/render/gpu'
    flags = ('-O1', '-g', '-ffp-contract=off', '-pthread', *SECTIONS, '-Wl,--gc-sections',
             *WARNINGS, '-Wno-unused-function', '-Wno-missing-field-initializers')
    if os.environ.get('AT1_HD_SANITIZE') == '1':
        flags += ('-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie')
    binary = NativeProgram(
        ('tests/rendering/textures/native_hd_snapshot_cpu.cpp', gpu / 'at1_hd_textures.cpp'),
        includes=(tmp_path, gpu, 'native', 'tests'), flags=flags, compiler='g++', timeout=180,
    ).build(tmp_path / 'native-hd-snapshot')
    run_native(binary, tmp_path / 'pack', drop_prefixes=('PS2_',),
               expect=('NATIVE_HD_SNAPSHOT PASS',), timeout=90)
