"""Exercise installed boot admission and low-level component/LBA fixtures.

Set AT1_COMPONENT_WIN_CXX to the native llvm-mingw clang++.exe (WSL) to run
these same cases on Windows. The Windows binary uses wide command-line paths.
"""
import hashlib
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import program_image
from windows_toolchain import windows_env as run_win_env
RUNTIME = ROOT / 'upstream/runtime/runtime'
SECTOR = 2048
ZERO_SHA = '0' * 64
FIXTURE_ELF = b'\x7fELF\x01\x01\x01'.ljust(61, b'\x7c')
WIN_CXX = os.environ.get('AT1_COMPONENT_WIN_CXX')
def native(path):
    if WIN_CXX and os.name != 'nt':
        return subprocess.check_output(['wslpath', '-w', str(path.absolute())], text=True).strip()
    return str(path)


def invoke(args, **kw):
    command = [str(a) for a in args]
    result = subprocess.run(command, capture_output=True, timeout=120, **kw)
    assert result.returncode == 0, (result.stdout + result.stderr).decode(errors='replace')
    return result


@pytest.fixture(scope='module')
def executable(tmp_path_factory):
    out = tmp_path_factory.mktemp('component-reader')
    win = WIN_CXX or os.name == 'nt'
    binary = out / ('disc.exe' if win else 'disc')
    compiler = [WIN_CXX] if WIN_CXX else shlex.split(os.environ.get('CXX', 'g++'))
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-pthread']
    if win:
        flags += ['-municode', '-static']
    elif os.environ.get('AT1_FILE_IO_SANITIZE') == '1':
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer', '-no-pie']
    sources = [ROOT / 'tests/component_disc_reader.cpp', RUNTIME / 'src/disc.cpp', RUNTIME.parent / 'core/runtime/src/os.cpp',
               ROOT / 'native/at1_game_data_layout.cpp']
    invoke([*compiler, *flags, '-I' + native(RUNTIME / 'include'),
            '-I' + native(RUNTIME.parent / 'host'),
            '-I' + native(RUNTIME.parent / 'core/runtime/include'),
            '-I' + native(RUNTIME.parent / 'core/runtime/src'), '-I' + native(ROOT / 'native'),
            *map(native, sources), '-o', native(binary)], env=run_win_env(out) if win else None)
    if WIN_CXX and os.name != 'nt':
        binary.chmod(0o700)
    return binary


def layout_bytes(logical, rows, digest=ZERO_SHA):
    return (f'AT1LAY01\n{logical}\t{digest}\n' + ''.join('\t'.join(map(str, row)) + '\n' for row in rows)).encode('ascii')


@pytest.fixture
def package(tmp_path):
    root = tmp_path / 'данные с пробелами'
    root.mkdir()
    layout, rows = named_package(root)
    data = bytes((i * 11 + i // 177) & 255 for i in range(2501))
    (root / 'system/MODULES/FIXTURE.IRX').write_bytes(data)
    rows[-1][1] = len(data)
    rows[-1][2] = hashlib.sha256(data).hexdigest()
    offset = 22 * SECTOR + len(data)
    tail = bytes([37]) * (80 * SECTOR - offset)
    (root / '_disc/gap-3.bin').write_bytes(tail)
    rows.append([offset, len(tail), hashlib.sha256(tail).hexdigest(), '_disc/gap-3.bin'])
    layout.write_bytes(layout_bytes(80 * SECTOR, rows))
    raw = tmp_path / 'source.iso'
    raw.write_bytes(b''.join(FIXTURE_ELF if row[3] == 'boot.elf' else (root / row[3]).read_bytes() for row in rows))
    return layout, raw, rows


def witness(binary, mode, layout, raw, part=None):
    baseline = raw.parent / 'baseline'
    if not baseline.exists():
        baseline.mkdir()
        named_package(baseline)
    return invoke([binary, mode, native(layout), native(raw), native(part or layout.parent / 'system/MODULES/FIXTURE.IRX')],
                  env=run_win_env(layout.parent.parent) if WIN_CXX else None)


@pytest.mark.parametrize('mode', ['bytes', 'held', 'truncate', 'positioned', 'program-snapshot'])
def test_installed_file_reads(executable, package, mode):
    layout, raw, _ = package
    part = layout.parent / program_image.MEMORY if mode == 'program-snapshot' else None
    witness(executable, mode, layout, raw, part)

def test_short_component_read_does_not_publish_and_can_retry(executable, package):
    layout, raw, _ = package
    witness(executable, 'short', layout, raw)


@pytest.mark.parametrize('truncate_tail', [False, True])
def test_layout_admits_more_directories_than_the_admission_cache(executable, package, truncate_tail):
    layout, raw, rows = package
    root = layout.parent
    logical = bytearray(raw.read_bytes())
    # More supported named directories than the Windows admission cache.
    # These remain real installed assets, not a bypass for arbitrary fixtures.
    for i, folder in enumerate([*range(40), 0, 39]):
        name = f'audio/many/dir{folder}/{i}.bin'
        part = root / name
        part.parent.mkdir(parents=True, exist_ok=True)
        content = bytes([i]) * SECTOR
        part.write_bytes(content[:-1] if truncate_tail and i == 41 else content)
        rows.append([len(logical), len(content), hashlib.sha256(content).hexdigest(), name])
        logical.extend(content)
    raw.write_bytes(logical)
    layout.write_bytes(layout_bytes(len(logical), rows))
    witness(executable, 'reject' if truncate_tail else 'bytes', layout, raw)


def test_retail_installed_directory_vs_original_geometry(executable, tmp_path):
    root = os.environ.get('AT1_INSTALLED_TEST_DATA', '')
    if not root:
        pytest.skip('AT1_INSTALLED_TEST_DATA selects a read-only imported retail tree')
    layout = Path(root) / 'disc.at1layout'
    invoke([executable, 'retail-directory', native(layout), '-', '-'],
           env=run_win_env(tmp_path) if WIN_CXX else None)


def write_component(root, name, data):
    files = program_image.split(bytes(data)) if name == 'boot.elf' else {name: data}
    for relative, content in files.items():
        path = root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)


def named_package(root):
    # No PVD, ISO root or file records: only the admitted index names these
    # components. A sector-based bootstrap cannot pass this fixture.
    cnf = b'BOOT2 = cdrom0:\\SLPS_256.04;1\r\n'
    elf = FIXTURE_ELF
    files = {0: ('_disc/gap-0.bin', bytes(20 * SECTOR)),
             20 * SECTOR: ('system/SYSTEM.CNF', cnf),
             20 * SECTOR + len(cnf): ('_disc/gap-1.bin', bytes(SECTOR - len(cnf))),
             21 * SECTOR: ('boot.elf', elf),
             21 * SECTOR + len(elf): ('_disc/gap-2.bin', bytes(SECTOR - len(elf))),
             22 * SECTOR: ('system/MODULES/FIXTURE.IRX', bytes(SECTOR))}
    rows = []
    for offset, (name, data) in files.items():
        write_component(root, name, data)
        rows.append([offset, len(data), hashlib.sha256(data).hexdigest(), name])
    layout = root / 'disc.at1layout'
    layout.write_bytes(layout_bytes(23 * SECTOR, rows))
    return layout, rows


def test_installed_program_bytes(executable, package):
    _, raw, _ = package
    layout, _ = named_package(raw.parent / 'данные с пробелами')
    witness(executable, 'boot', layout, raw)


@pytest.mark.parametrize('fault', ['unmapped', 'unaligned'])
def test_installed_rejects_incoherent_roster(executable, package, fault):
    original_layout, raw, _ = package
    layout, rows = named_package(original_layout.parent)
    root = layout.parent
    if fault == 'unmapped':
        (root / 'system/MODULES/FIXTURE.IRX').replace(root / 'unmapped.bin')
        rows[-1][3] = 'unmapped.bin'
    else:
        rows[-2][1] += 1
        rows[-1][0] += 1
        rows[-1][1] -= 1
        gap = root / rows[-2][3]
        gap.write_bytes(gap.read_bytes() + b'X')
        module = root / rows[-1][3]
        module.write_bytes(module.read_bytes()[1:])
    layout.write_bytes(layout_bytes(23 * SECTOR, rows))
    witness(executable, 'reject-installed', layout, raw)


@pytest.mark.parametrize('case', ['raw-with-suffix', 'unknown-family', 'unknown-version', 'gap', 'overlap',
                                  'duplicate', 'size', 'trailing-lf', 'crlf', 'sha', 'traversal', 'device',
                                  'missing', 'legacy-only', 'program-sha', 'program-header', 'logical-cap',
                                  'index-cap', 'extent-cap', 'directory', 'decimal'])
def test_layout_refuses_invalid_sources(executable, package, case):
    layout, raw, rows = package
    if case == 'raw-with-suffix':
        shutil.copyfile(raw, layout)
    elif case == 'unknown-family':
        layout = layout.with_suffix('.iso')
        image = bytearray(raw.read_bytes())
        image[:8] = b'AT1LAY99'  # valid raw PVD must not save this mount
        layout.write_bytes(image)
    else:
        image_size = raw.stat().st_size
        memory = layout.parent / program_image.MEMORY
        if case == 'gap':
            rows[1][0] += 1
        if case == 'overlap':
            rows[1][0] -= 1
        if case == 'duplicate':
            rows[1][3] = rows[0][3].upper()
        if case == 'size':
            memory.write_bytes(b'short')
        if case in ('program-sha', 'program-header'):
            corrupt = bytearray(memory.read_bytes())
            corrupt[-1 if case == 'program-sha' else 0] ^= 1
            memory.write_bytes(corrupt)
        if case == 'sha':
            rows[1][2] = 'A' * 64
        if case == 'traversal':
            rows[1][3] = '_disc/../boot.elf'
        if case == 'device':
            rows[1][3] = 'system/AUX.dat'
        if case == 'decimal':
            rows[1][0] = '0' + str(rows[1][0])
        if case in ('missing', 'legacy-only', 'directory'):
            memory.unlink()
        if case == 'legacy-only':
            (layout.parent / 'boot.elf').write_bytes(FIXTURE_ELF)
        if case == 'directory':
            memory.mkdir()
        if case == 'logical-cap':
            image_size = (16 << 30) + SECTOR
        if case == 'extent-cap':
            image_size = 3 * SECTOR
            rows = [(i, 1, ZERO_SHA, f'part{i}') for i in range(4096)] + [(4096, 2048, ZERO_SHA, 'tail')]
        data = layout_bytes(image_size, rows)
        if case == 'index-cap':
            data = data.ljust((1 << 20) + 1, b'\0')
        if case == 'unknown-version':
            data = b'AT1LAY99' + data[8:]
        if case == 'trailing-lf':
            data = data[:-1]
        if case == 'crlf':
            data = data.replace(b'\n', b'\r\n')
        layout.write_bytes(data)
    witness(executable, 'reject', layout, raw)


@pytest.mark.skipif(os.name == 'nt' or bool(WIN_CXX), reason='POSIX symbolic link and FIFO fixtures')
@pytest.mark.parametrize('location', ['component', 'ancestor', 'index', 'fifo'])
def test_refuses_filesystem_redirects(executable, package, location):
    layout, raw, _ = package
    if location == 'component':
        part = layout.parent / program_image.MEMORY
        outside = raw.parent / 'outside.at1data'
        part.rename(outside)
        part.symlink_to(outside)
    elif location == 'ancestor':
        directory = layout.parent / 'system/MODULES'
        outside = raw.parent / 'outside-assets'
        directory.rename(outside)
        directory.symlink_to(outside, target_is_directory=True)
    elif location == 'index':
        outside = layout.with_name('index.txt')
        layout.rename(outside)
        layout.symlink_to(outside)
    else:
        part = layout.parent / program_image.MEMORY
        part.unlink()
        os.mkfifo(part)
    witness(executable, 'reject', layout, raw)
