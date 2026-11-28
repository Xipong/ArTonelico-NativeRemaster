"""Real FILEIO/disc/component byte reads, without game data or GPU SDKs."""
import hashlib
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
    data = bytearray(12 * game_data.BLOCK)
    start = 31 * game_data.SECTOR
    length = 5 * game_data.BLOCK + 29123
    data[start:start + length] = bytes((i * 13 + i // 257) & 255 for i in range(length))
    # Include an all-zero region and unaligned file EOF in the installed asset.
    data[3 * game_data.BLOCK:4 * game_data.BLOCK] = bytes(game_data.BLOCK)
    image = root / 'source.iso'
    image.write_bytes(data)
    expected = root / 'expected.bin'
    expected.write_bytes(data[start:start + length])
    layout = write_layout(root, data, start + length)
    return image, layout, expected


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
             (31 * sector, end, 'assets/RPK.BIN'),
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
    (root / 'source.iso').write_bytes(data)  # Byte oracle only; never mounted.
    return layout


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


def test_real_file_reads_and_existing_fd_state(executable, payload):
    mode = 'native'
    image, layout, expected = payload
    result = run(executable, mode, layout, expected)
    assert result['state_bytes'] == 37
    assert result['measured_reads'] == 4096
    assert result['temporary_allocations'] == 0
    assert result['requested_bytes'] == 4096 * 17


def test_bounded_whole_files_and_actual_module_consumer(executable, payload):
    mode = 'native'
    image, layout, expected = payload
    result = run(executable, 'whole-' + mode, layout, expected)
    length = expected.stat().st_size
    assert result['file_bytes'] == length
    assert result['requested_bytes'] == length


def test_native_post_open_truncation_is_not_zero_filled(executable, payload):
    _, layout, expected = payload
    run(executable, 'truncated', layout, expected)


def test_exact_bounds_and_source_failure(executable, payload):
    _, layout, expected = payload
    run(executable, 'exact', layout, expected)

@pytest.fixture
def loadfile_payload(payload):
    image, layout, expected = payload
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
    write_layout(layout.parent, data, 31 * game_data.SECTOR + len(elf))
    return image, layout, expected


@pytest.mark.parametrize('mode', ['native', 'truncated'])
def test_actual_loadfile_elf_consumer(loadfile_executable, loadfile_payload, mode):
    image, layout, expected = loadfile_payload
    result = run(loadfile_executable, 'load-' + mode,
                 layout, expected)
    assert result['checks'] >= 10


def test_iopheap_method_body_reads_and_publishes_mirrored_memory(iopheap_executable, payload):
    mode = 'iopheap-native'
    image, layout, expected = payload
    run(iopheap_executable, mode, layout, expected)


def test_iopheap_short_read_publishes_only_completed_chunks_and_closes_fd(iopheap_executable, payload):
    _, layout, expected = payload
    run(iopheap_executable, 'iopheap-truncated', layout, expected)


def test_iopheap_publication_component_measurement(iopheap_executable, payload):
    image, _, expected = payload
    report = run(iopheap_executable, 'iopheap-copy', image, expected)
    assert report['copy_bytes'] == 65536 and report['copies_per_sample'] == 1024
    assert report['samples'] == 9
    # CPU scheduling and sanitizers affect time; correctness never depends on
    # a noisy speed threshold. This is a publication microbenchmark, not FPS.
    assert report['old_median_ns'] > 0 and report['bulk_median_ns'] > 0
