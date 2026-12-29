"""Real EE interrupt delivery and fixed dispatch after FlushCache and iFlushCache."""
import os
from pathlib import Path
from native_fixture_build import runtime_core, NativeProgram, ROOT, SECTIONS, run_native


def runtime_path():
    return Path(os.environ.get('AT1_RUNTIME', ROOT / 'upstream/runtime')).resolve()


def ee_program(source, stubs, *extra):
    runtime = runtime_path()
    src = runtime / 'runtime/src'
    core = runtime_core() / 'runtime'
    flags = ('-fsanitize=undefined', '-fno-sanitize-recover=all') if os.environ.get('AT1_EE_SANITIZE') else ()
    return NativeProgram(
        sources=(source, Path(__file__).with_name(stubs),
                 core / 'src/ee/hw.cpp', core / 'src/ee_interrupts.cpp', core / 'src/ee/kernel.cpp', src / 'system.cpp',
                 *(core / 'src' / name for name in extra), src / 'graphics_sync.cpp'),
        includes=(runtime_core() / 'tests', runtime / 'runtime/include', 'native', runtime / 'engine/include', runtime / 'host', src),
        flags=('-O0', *SECTIONS, *flags, '-include', ROOT / 'tests/ee_pending_gcc.hpp'),
        link=('-Wl,--gc-sections',), timeout=180,
    )


def test_ee_pending(tmp_path):
    exe = ee_program(runtime_path() / 'tests/ei_pending.cpp', 'ee_pending_stubs.cpp', 'dispatch.cpp').build(tmp_path / 'ee-pending')
    run_native(exe, timeout=60, drop_prefixes=('PS2_',), expect=('ei pending: 0 failed',))


def test_ee_icache(tmp_path):
    exe = ee_program(runtime_core() / 'tests/ee_icache.cpp', 'ee_icache_stubs.cpp', 'dispatch.cpp').build(tmp_path / 'ee-icache')
    for number in (0x64, 0x68, -0x68):
        for mode in range(4):
            run_native(exe, mode, number, timeout=60, drop_prefixes=('PS2_',),
                       expect=('PASS, fixed ELF entries and holes',))
