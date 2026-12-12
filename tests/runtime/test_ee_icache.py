"""Real dispatcher/module rematching after FlushCache and iFlushCache."""
import os
from pathlib import Path
from native_fixture_build import NativeProgram, ROOT, SECTIONS, run_native


def test_ee_icache(tmp_path):
    runtime = Path(os.environ.get('AT1_RUNTIME', ROOT / 'upstream/runtime')).resolve()
    source = runtime / 'runtime/src'
    flags = ('-fsanitize=undefined', '-fno-sanitize-recover=all') if os.environ.get('AT1_EE_SANITIZE') else ()
    exe = NativeProgram(
        sources=('tests/runtime/ee_icache_stubs.cpp', runtime / 'tests/ee_icache.cpp',
                 source / 'hw.cpp', source / 'kernel.cpp', source / 'system.cpp',
                 source / 'dispatch.cpp', source / 'graphics_sync.cpp'),
        includes=(runtime / 'runtime/include', 'native', runtime / 'engine/include', source),
        flags=('-O0', *SECTIONS, *flags, '-include', ROOT / 'tests/ee_pending_gcc.hpp'),
        link=('-Wl,--gc-sections',), timeout=180,
    ).build(tmp_path / 'ee-icache')
    for number in (0x64, 0x68, -0x68):
        for mode in range(4):
            run_native(exe, mode, number, timeout=60, drop_prefixes=('PS2_',),
                       expect=('PASS, image reselected and unmatched code rejected',))
