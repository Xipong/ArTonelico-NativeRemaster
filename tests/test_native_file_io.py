"""Real FILEIO/disc/native-pack byte reads, without game data or GPU SDKs."""
import importlib.util
import json
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime'
spec = importlib.util.spec_from_file_location('file_io_game_data', ROOT / 'tools/build_game_data.py')
game_data = importlib.util.module_from_spec(spec)
spec.loader.exec_module(game_data)


@pytest.fixture(scope='module')
def executable(tmp_path_factory):
    return compile_fixture(tmp_path_factory, 'native-file-io', 'native_file_io_cpu.cpp',
                           [RUNTIME / 'src/iop/io.cpp', RUNTIME / 'src/iop/cdvd.cpp'])


@pytest.fixture(scope='module')
def loadfile_executable(tmp_path_factory):
    return compile_fixture(tmp_path_factory, 'native-loadfile', 'native_loadfile_cpu.cpp', [])


@pytest.fixture(scope='module')
def iopheap_executable(tmp_path_factory):
    # The fixture includes the complete production sif.cpp translation unit and
    # executes its method-3 body. libs.cpp supplies the real put_ram owner;
    # linker GC removes uncalled scheduler/HLE functions, not a mocked copy.
    return compile_fixture(tmp_path_factory, 'native-iopheap', 'native_iopheap_cpu.cpp',
                           [RUNTIME / 'src/iop/io.cpp', RUNTIME / 'src/iop/libs.cpp'])


def compile_fixture(tmp_path_factory, name, source, extra_sources):
    root = tmp_path_factory.mktemp(name)
    binary = root / name
    compiler = shlex.split(os.environ.get('CXX', 'g++'))
    if not compiler or not shutil.which(compiler[0]):
        pytest.fail('C++20 compiler unavailable')
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-pthread',
             '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections']
    if os.environ.get('AT1_FILE_IO_SANITIZE') == '1':
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer', '-no-pie']
    command = [*compiler, *flags, '-I' + str(RUNTIME / 'include'), '-I' + str(RUNTIME / 'src'),
               str(ROOT / 'tests' / source), *map(str, extra_sources),
               *map(str, (RUNTIME / 'src' / name for name in
                          ('disc.cpp', 'at1_game_data_pak.cpp', 'at1_game_data_layout.cpp'))), '-o', str(binary)]
    result = subprocess.run(command, capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    return binary


def record(name, sector, size, directory=False):
    name = name.encode('ascii') if isinstance(name, str) else name
    result = bytearray((33 + len(name) + 1) & ~1)
    result[0] = len(result)
    struct.pack_into('<I', result, 2, sector)
    struct.pack_into('>I', result, 6, sector)
    struct.pack_into('<I', result, 10, size)
    struct.pack_into('>I', result, 14, size)
    result[25] = 2 if directory else 0
    result[32] = len(name)
    result[33:33 + len(name)] = name
    return result


@pytest.fixture
def payload(tmp_path):
    root = tmp_path / 'данные с пробелами'
    root.mkdir()
    data = bytearray(12 * game_data.BLOCK)
    start = 31 * game_data.SECTOR
    length = 5 * game_data.BLOCK + 29123
    data[start:start + length] = bytes((i * 13 + i // 257) & 255 for i in range(length))
    # The source deliberately crosses a sector, several native blocks and one
    # canonical sparse block. The native decoder must synthesize only this zero.
    data[3 * game_data.BLOCK:4 * game_data.BLOCK] = bytes(game_data.BLOCK)
    pvd = memoryview(data)[16 * game_data.SECTOR:17 * game_data.SECTOR]
    pvd[:7] = b'\x01CD001\x01'
    struct.pack_into('<I', pvd, 80, len(data) // game_data.SECTOR)
    root_record = record(b'\0', 20, game_data.SECTOR, True)
    pvd[156:156 + len(root_record)] = root_record
    directory = (root_record + record(b'\1', 20, game_data.SECTOR, True)
                 + record('DATA.BIN;1', 31, length) + record('EMPTY.BIN;1', 31, 0)
                 + record('DIRECTORY', 20, game_data.SECTOR, True)
                 + record('HUGE.BIN;1', 31, 0xffffffff)
                 + record('OUTSIDE.BIN;1', 0xffffffff, 17))
    data[20 * game_data.SECTOR:20 * game_data.SECTOR + len(directory)] = directory
    image = root / 'source.iso'
    image.write_bytes(data)
    expected = root / 'expected.bin'
    expected.write_bytes(data[start:start + length])
    pack = root / 'disc.at1pak'
    game_data.write_pak(image, pack)
    return image, pack, expected


def run(executable, mode, image, expected):
    env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
    env['PS2_IOP_LOAD'] = '1'
    result = subprocess.run([str(executable), mode, str(image), str(expected)], env=env,
                            capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    report = json.loads(result.stdout)
    assert report['case'] == mode and report['checks'] > 10
    print(result.stdout.strip())
    return report


@pytest.mark.parametrize('mode', ['native', 'legacy'])
def test_real_file_reads_and_existing_fd_state(executable, payload, mode):
    image, pack, expected = payload
    result = run(executable, mode, pack if mode == 'native' else image, expected)
    assert result['state_bytes'] == 37
    assert result['measured_reads'] == 4096
    assert result['temporary_allocations'] == (0 if mode == 'native' else 4096)
    assert result['requested_bytes'] == 4096 * (17 if mode == 'native' else game_data.SECTOR)


@pytest.mark.parametrize('mode', ['native', 'legacy'])
def test_bounded_whole_files_and_actual_module_consumer(executable, payload, mode):
    image, pack, expected = payload
    result = run(executable, 'whole-' + mode, pack if mode == 'native' else image, expected)
    length = expected.stat().st_size
    assert result['file_bytes'] == length
    assert result['requested_bytes'] == (length if mode == 'native' else
                                         (length + game_data.SECTOR - 1) // game_data.SECTOR * game_data.SECTOR)


def test_native_crc_failure_keeps_guest_publication_and_fd_position(executable, payload):
    _, pack, expected = payload
    raw = bytearray(pack.read_bytes())
    offset, size, _ = struct.unpack_from('<QII', raw, 128 + 4 * 16)
    assert size == game_data.BLOCK
    raw[offset] ^= 1
    pack.write_bytes(raw)
    run(executable, 'crc', pack, expected)


def test_native_post_open_truncation_is_not_zero_filled(executable, payload):
    _, pack, expected = payload
    run(executable, 'truncated', pack, expected)


def test_exact_bounds_short_reads_and_legacy_sector_fallback(executable, payload):
    image, _, expected = payload
    run(executable, 'exact', image, expected)


@pytest.fixture
def loadfile_payload(payload):
    image, pack, expected = payload
    pack = pack.with_name('loadfile.at1pak')
    elf = bytearray(expected.read_bytes())
    elf[:512] = bytes(512)
    elf[:7] = b'\x7fELF\x01\x01\x01'
    struct.pack_into('<HHIIIIIHHHHHH', elf, 16, 2, 8, 1, 0x100010, 0x34, 0x80,
                     0, 52, 32, 1, 40, 3, 2)
    struct.pack_into('<IIIIIIII', elf, 0x34, 1, 512, 0x100000, 0, len(elf) - 512,
                     len(elf) + 512, 0, 0)
    names = b'\0.slice\0.names\0'
    elf[256:256 + len(names)] = names
    struct.pack_into('<IIIIIIIIII', elf, 0x80 + 40, 1, 1, 0, 0x200000, 768, 37, 0, 0, 0, 0)
    struct.pack_into('<IIIIIIIIII', elf, 0x80 + 80, 8, 3, 0, 0, 256, len(names), 0, 0, 0, 0)
    expected.write_bytes(elf)
    data = bytearray(image.read_bytes())
    data[31 * game_data.SECTOR:31 * game_data.SECTOR + len(elf)] = elf
    image.write_bytes(data)
    game_data.write_pak(image, pack)
    return image, pack, expected


@pytest.mark.parametrize('mode', ['native', 'legacy', 'crc', 'truncated', 'short', 'zero'])
def test_actual_loadfile_elf_consumer(loadfile_executable, loadfile_payload, mode):
    image, pack, expected = loadfile_payload
    if mode == 'crc':
        raw = bytearray(pack.read_bytes())
        offset, size, _ = struct.unpack_from('<QII', raw, 128 + 4 * 16)
        assert size == game_data.BLOCK
        raw[offset] ^= 1
        pack.write_bytes(raw)
    result = run(loadfile_executable, 'load-' + mode,
                 pack if mode in {'native', 'crc', 'truncated'} else image, expected)
    assert result['checks'] >= 10


@pytest.mark.parametrize('mode', ['iopheap-native', 'iopheap-legacy'])
def test_iopheap_method_body_reads_and_publishes_mirrored_memory(iopheap_executable, payload, mode):
    image, pack, expected = payload
    run(iopheap_executable, mode, pack if mode == 'iopheap-native' else image, expected)


def test_iopheap_crc_failure_publishes_only_completed_chunks_and_closes_fd(iopheap_executable, payload):
    _, pack, expected = payload
    raw = bytearray(pack.read_bytes())
    offset, size, _ = struct.unpack_from('<QII', raw, 128 + 4 * 16)
    assert size == game_data.BLOCK
    raw[offset] ^= 1
    pack.write_bytes(raw)
    run(iopheap_executable, 'iopheap-crc', pack, expected)


def test_iopheap_short_read_publishes_only_completed_chunks_and_closes_fd(iopheap_executable, payload):
    _, pack, expected = payload
    run(iopheap_executable, 'iopheap-truncated', pack, expected)


def test_iopheap_publication_component_measurement(iopheap_executable, payload):
    image, _, expected = payload
    report = run(iopheap_executable, 'iopheap-copy', image, expected)
    assert report['copy_bytes'] == 65536 and report['copies_per_sample'] == 1024
    assert report['samples'] == 9
    # CPU scheduling and sanitizers affect time; correctness never depends on
    # a noisy speed threshold. This is a publication microbenchmark, not FPS.
    assert report['old_median_ns'] > 0 and report['bulk_median_ns'] > 0
