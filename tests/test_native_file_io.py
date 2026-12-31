"""Retail LOADFILE callers and component IO through a synthetic installation."""
import hashlib
import json
import os
from pathlib import Path
import struct
import sys

import pytest
from native_fixture_build import NativeProgram, ROOT, SECTIONS, WARNINGS, run_native
from test_component_disc_reader import FIXTURE_ELF, write_component

RUNTIME = ROOT / 'upstream/runtime/runtime'
CORE_IOP = RUNTIME.parent / 'core/runtime/src/iop'
sys.path.insert(0, str(ROOT / 'tools'))
import at1_iso_root as game_data
from aot_stage import verify_retail_callers, verify_retired_range


def test_retail_has_no_callers_for_loading_another_ee_program():
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not elf.is_file():
        pytest.skip('requires the retail ELF')
    image = elf.read_bytes()
    # The two SDK wrappers for loading EE programs call only their shared body.
    verify_retired_range(image, 0x34BB08, 0x34BC58, {0x34BB08: (0x34BC18, 0x34BC44)})
    # Both callers of the other variable-method wrapper set a4 to 0 (load IRX).
    verify_retail_callers(image, {0x34B8A0: (0x34BAD4, 0x34BAF0)})
    for pc in (0x34BACC, 0x34BAF4):
        assert struct.unpack_from('<I', image, pc - 0xFF000)[0] == 0x0000402D  # daddu a4, zero, zero


@pytest.fixture(scope='module')
def executable(tmp_path_factory):
    return compile_iop_fixture(tmp_path_factory, 'native-file-io', 'native_file_io_cpu.cpp',
                               [CORE_IOP / 'io.cpp', CORE_IOP / 'cdvd.cpp'])

@pytest.fixture(scope='module')
def iopheap_executable(tmp_path_factory):
    # The fixture includes the complete production sif.cpp translation unit and
    # executes its method-3 body. libs.cpp supplies the real put_ram owner;
    # Clang or the linker discards uncalled scheduler/HLE functions.
    return compile_iop_fixture(tmp_path_factory, 'native-iopheap', 'native_iopheap_cpu.cpp',
                               [CORE_IOP / 'io.cpp', CORE_IOP / 'libs.cpp'])


def compile_iop_fixture(tmp_path_factory, name, source, extra_sources, extra_flags=()):
    entry = ROOT / 'tests/file_io_main.cpp'
    if os.name == 'nt':
        return compile_fixture(tmp_path_factory, name, source, extra_sources, extra_flags, llvm_entry=entry)
    return compile_fixture(tmp_path_factory, name, source, [*extra_sources, entry], extra_flags)


def compile_fixture(tmp_path_factory, name, source, extra_sources, extra_flags=(), *, llvm_entry=None):
    flags = ('-O2', *WARNINGS, '-pthread', *SECTIONS, '-Wl,--gc-sections', *extra_flags)
    if os.environ.get('AT1_FILE_IO_SANITIZE') == '1':
        flags += ('-fno-omit-frame-pointer',)
    program = NativeProgram(
        (ROOT / 'tests' / source, *extra_sources, RUNTIME / 'src/disc.cpp', 'native/at1_game_data_layout.cpp'),
        ('native', RUNTIME / 'include', RUNTIME / 'src'), flags, compiler='g++',
        sanitize_env='AT1_FILE_IO_SANITIZE', timeout=180, llvm_entry=llvm_entry,
        link=('-municode',) if llvm_entry else ())
    return program.build(tmp_path_factory.mktemp(name) / name)


@pytest.fixture
def payload(tmp_path):
    root = tmp_path / 'данные с пробелами'
    root.mkdir()
    data = bytearray(12 * (64 << 10))
    start = 31 * game_data.SECTOR
    length = 5 * (64 << 10) + 29123
    data[start:start + length] = bytes((i * 13 + i // 257) & 255 for i in range(length))
    # Include an all-zero region and unaligned file EOF in the installed asset.
    data[3 * (64 << 10):4 * (64 << 10)] = bytes((64 << 10))
    expected = root / 'expected.bin'
    expected.write_bytes(data[start:start + length])
    layout = write_layout(root, data, start + length)
    return root / 'source.iso', layout, expected


def write_layout(root, data, end):
    """Mount the same named components as PLAYER, without an ISO filesystem."""
    sector = game_data.SECTOR
    cnf = b'BOOT2 = cdrom0:\\SLPS_256.04;1\r\n'
    elf = FIXTURE_ELF
    data[20 * sector:20 * sector + len(cnf)] = cnf
    data[21 * sector:21 * sector + len(elf)] = elf
    spans = [(0, 20 * sector, '_disc/gap-0.bin'),
             (20 * sector, 20 * sector + len(cnf), 'system/SYSTEM.CNF'),
             (20 * sector + len(cnf), 21 * sector, '_disc/gap-1.bin'),
             (21 * sector, 21 * sector + len(elf), 'boot.elf'),
             (21 * sector + len(elf), 31 * sector, '_disc/gap-2.bin'),
             (31 * sector, end, 'system/MODULES/FIXTURE.IRX'),
             (end, len(data), '_disc/gap-3.bin')]
    rows = [f'AT1LAY01\n{len(data)}\t{hashlib.sha256(data).hexdigest()}\n']
    for start, stop, name in spans:
        content = data[start:stop]
        if content:
            write_component(root, name, content)
            rows.append(f'{start}\t{len(content)}\t{hashlib.sha256(content).hexdigest()}\t{name}\n')
    layout = root / 'disc.at1layout'
    layout.write_bytes(''.join(rows).encode('ascii'))
    (root / 'source.iso').write_bytes(data)  # Byte oracle for disc transfer and FILEIO span tests.
    return layout


def run(executable, mode, layout, expected):
    result = run_native(executable, mode, layout, expected, drop_prefixes=('PS2_',),
                        environment={'PS2_IOP_LOAD': '1'}, timeout=60)
    report = json.loads(result.stdout)
    assert report['case'] == mode
    return report


def test_real_file_reads_and_existing_fd_state(executable, payload):
    _, layout, expected = payload
    run(executable, 'native', layout, expected)


def test_bounded_whole_files_and_actual_module_consumer(executable, payload):
    _, layout, expected = payload
    result = run(executable, 'whole-native', layout, expected)
    length = expected.stat().st_size
    assert result['file_bytes'] == length
    assert result['requested_bytes'] == length


def test_native_post_open_truncation_is_not_zero_filled(executable, payload):
    _, layout, expected = payload
    run(executable, 'truncated', layout, expected)


def test_iopheap_method_body_reads_and_publishes_mirrored_memory(iopheap_executable, payload):
    _, layout, expected = payload
    run(iopheap_executable, 'iopheap-native', layout, expected)


def test_iopheap_short_read_publishes_only_completed_chunks_and_closes_fd(iopheap_executable, payload):
    _, layout, expected = payload
    run(iopheap_executable, 'iopheap-truncated', layout, expected)
