"""Retail LOADFILE callers and component IO through a synthetic installation."""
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

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime'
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
    return compile_fixture(tmp_path_factory, 'native-file-io', 'native_file_io_cpu.cpp',
                           [RUNTIME / 'src/iop/io.cpp', RUNTIME / 'src/iop/cdvd.cpp'])

@pytest.fixture(scope='module')
def iopheap_executable(tmp_path_factory):
    # The fixture includes the complete production sif.cpp translation unit and
    # executes its method-3 body. libs.cpp supplies the real put_ram owner;
    # linker GC removes uncalled scheduler/HLE functions, not a mocked copy.
    return compile_fixture(tmp_path_factory, 'native-iopheap', 'native_iopheap_cpu.cpp',
                           [RUNTIME / 'src/iop/io.cpp', RUNTIME / 'src/iop/libs.cpp'])


def compile_fixture(tmp_path_factory, name, source, extra_sources, extra_flags=()):
    root = tmp_path_factory.mktemp(name)
    binary = root / name
    compiler = shlex.split(os.environ.get('CXX', 'g++'))
    if not compiler or not shutil.which(compiler[0]):
        pytest.fail('C++20 compiler unavailable')
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-pthread',
             '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections']
    if os.environ.get('AT1_FILE_IO_SANITIZE') == '1':
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer', '-no-pie']
    command = [*compiler, *flags, *extra_flags, '-I' + str(ROOT / 'native'),
               '-I' + str(RUNTIME / 'include'), '-I' + str(RUNTIME / 'src'),
               str(ROOT / 'tests' / source), *map(str, extra_sources),
               str(RUNTIME / 'src/disc.cpp'), str(ROOT / 'native/at1_game_data_layout.cpp'), '-o', str(binary)]
    result = subprocess.run(command, capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    return binary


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
    elf = b'\x7fELF\x01\x01\x01'.ljust(61, b'\x7c')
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
            part = root / name
            part.parent.mkdir(parents=True, exist_ok=True)
            part.write_bytes(content)
            rows.append(f'{start}\t{len(content)}\t{hashlib.sha256(content).hexdigest()}\t{name}\n')
    layout = root / 'disc.at1layout'
    layout.write_bytes(''.join(rows).encode('ascii'))
    (root / 'source.iso').write_bytes(data)  # Byte oracle for disc transfer and FILEIO span tests.
    return layout


def run(executable, mode, layout, expected):
    env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
    env['PS2_IOP_LOAD'] = '1'
    result = subprocess.run([str(executable), mode, str(layout), str(expected)], env=env,
                            capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    report = json.loads(result.stdout)
    assert report['case'] == mode
    print(result.stdout.strip())
    return report


def test_real_file_reads_and_existing_fd_state(executable, payload):
    _, layout, expected = payload
    run(executable, 'native', layout, expected)


def test_bounded_whole_files_and_actual_module_consumer(executable, payload):
    mode = 'native'
    _, layout, expected = payload
    result = run(executable, 'whole-' + mode, layout, expected)
    length = expected.stat().st_size
    assert result['file_bytes'] == length
    assert result['requested_bytes'] == length


def test_native_post_open_truncation_is_not_zero_filled(executable, payload):
    _, layout, expected = payload
    run(executable, 'truncated', layout, expected)


def test_iopheap_method_body_reads_and_publishes_mirrored_memory(iopheap_executable, payload):
    mode = 'iopheap-native'
    _, layout, expected = payload
    run(iopheap_executable, mode, layout, expected)


def test_iopheap_short_read_publishes_only_completed_chunks_and_closes_fd(iopheap_executable, payload):
    _, layout, expected = payload
    run(iopheap_executable, 'iopheap-truncated', layout, expected)
