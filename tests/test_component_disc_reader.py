"""Exercise installed boot admission and low-level component/LBA fixtures.

Set AT1_COMPONENT_WIN_CXX to the native llvm-mingw clang++.exe (WSL) to run
these same cases on Windows. The Windows binary uses wide command-line paths.
"""
import hashlib
import importlib.util
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime'
SECTOR = 2048
ZERO_SHA = '0' * 64
WIN_CXX = os.environ.get('AT1_COMPONENT_WIN_CXX')
spec = importlib.util.spec_from_file_location('build_game_data', ROOT / 'tools/build_game_data.py')
assert spec is not None and spec.loader is not None
game_data = importlib.util.module_from_spec(spec)
spec.loader.exec_module(game_data)


def native(path):
    if WIN_CXX and os.name != 'nt':
        return subprocess.check_output(['wslpath', '-w', str(path.absolute())], text=True).strip()
    return str(path)


def run_win_env(tmp):
    env = os.environ.copy()
    env['TEMP'] = env['TMP'] = native(tmp)
    env['WSLENV'] = ':'.join([s for s in env.get('WSLENV', '').split(':')
                             if s and s.split('/')[0] not in {'TEMP', 'TMP'}] + ['TEMP', 'TMP'])
    return env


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
    sources = [ROOT / 'tests/component_disc_reader.cpp', RUNTIME / 'src/disc.cpp',
               RUNTIME / 'src/at1_game_data_layout.cpp']
    invoke([*compiler, *flags, '-I' + native(RUNTIME / 'include'),
            '-I' + native(RUNTIME.parent / 'host'),
            *map(native, sources), '-o', native(binary)], env=run_win_env(out) if win else None)
    if WIN_CXX and os.name != 'nt':
        binary.chmod(0o700)
    return binary


def record(name, lba, size, directory=False):
    data = bytearray((34 + len(name)) & ~1)
    data[0] = len(data)
    struct.pack_into('<I', data, 2, lba)
    struct.pack_into('>I', data, 6, lba)
    struct.pack_into('<I', data, 10, size)
    struct.pack_into('>I', data, 14, size)
    data[25] = 2 if directory else 0
    data[32] = len(name)
    data[33:33 + len(name)] = name
    return data


def iso_bytes():
    image = bytearray((i * 11 + i // 177) & 255 for i in range(80 * SECTOR))
    for base, file in [(0, 26), (40, 25)]:
        pvd = (base + 16) * SECTOR
        image[pvd:pvd + 7] = b'\x01CD001\x01'
        struct.pack_into('<I', image, pvd + 80, 40)
        root = record(b'\0', 20, SECTOR, True)
        image[pvd + 156:pvd + 156 + len(root)] = root
        directory = root + record(b'\1', 20, SECTOR, True) + record(b'DATA.BIN;1', file, 2501)
        if not base:
            config = b'BOOT2 = cdrom0:\\GAME.ELF;1\r\n'
            image[21 * SECTOR:21 * SECTOR + len(config)] = config
            image[23 * SECTOR:23 * SECTOR + 7] = b'\x7fELF\x01\x01\x01'
            directory += record(b'SYSTEM.CNF;1', 21, len(config)) + record(b'GAME.ELF;1', 23, 61)
        start = (base + 20) * SECTOR
        image[start:start + SECTOR] = directory.ljust(SECTOR, b'\0')
    return image


def layout_bytes(logical, rows, digest=ZERO_SHA):
    return (f'AT1LAY01\n{logical}\t{digest}\n' + ''.join('\t'.join(map(str, row)) + '\n' for row in rows)).encode('ascii')


@pytest.fixture
def package(tmp_path):
    root = tmp_path / 'данные с пробелами'
    root.mkdir()
    raw, layout = tmp_path / 'source.iso', root / 'disc.at1layout'
    image = iso_bytes()
    raw.write_bytes(image)
    rows = []
    cuts = [0, 16 * SECTOR + 5, 20 * SECTOR + 27, 23 * SECTOR, 23 * SECTOR + 61,
            27 * SECTOR + 115, 56 * SECTOR + 2, len(image)]
    paths = ['_disc/gap-0.bin', '_disc/gap-1.bin', 'system/core.bin', 'boot.elf',
             'assets/RPK.BIN', 'audio/TAIL.AFS', 'movies/layer2.bin']
    for start, end, name in zip(cuts, cuts[1:], paths):
        part = root / name
        part.parent.mkdir(exist_ok=True)
        payload = image[start:end]
        part.write_bytes(payload)
        rows.append([start, len(payload), hashlib.sha256(payload).hexdigest(), name])
    layout.write_bytes(layout_bytes(len(image), rows, hashlib.sha256(image).hexdigest()))
    return layout, raw, rows


def witness(binary, mode, layout, raw, part=None):
    return invoke([binary, mode, native(layout), native(raw), native(part or layout.parent / 'boot.elf')],
                  env=run_win_env(layout.parent.parent) if WIN_CXX else None)


@pytest.mark.parametrize('mode', ['bytes', 'held', 'truncate'])
def test_full_disc_reads(executable, package, mode):
    layout, raw, _ = package
    witness(executable, mode, layout, raw)


@pytest.mark.parametrize('truncate_tail', [False, True])
def test_layout_admits_more_directories_than_the_admission_cache(executable, package, truncate_tail):
    layout, raw, rows = package
    root = layout.parent
    first = (root / rows[0][3]).read_bytes()
    sliced = []
    # Fill the Windows admission cache. Revisit both an early and a late
    # directory; a late directory must use the ordinary uncached path.
    for i, folder in enumerate([*range(40), 0, 39]):
        start = len(first) * i // 42
        end = len(first) * (i + 1) // 42
        part = root / 'many' / f'dir{folder}' / f'{i}.bin'
        part.parent.mkdir(parents=True, exist_ok=True)
        payload = first[start:end]
        part.write_bytes(payload[:-1] if truncate_tail and i == 41 else payload)
        sliced.append((start, len(payload), hashlib.sha256(payload).hexdigest(), part.relative_to(root).as_posix()))
    layout.write_bytes(layout_bytes(raw.stat().st_size, sliced + rows[1:]))
    witness(executable, 'reject' if truncate_tail else 'bytes', layout, raw)


def test_retail_installed_directory_vs_original_geometry(executable, tmp_path):
    root = os.environ.get('AT1_INSTALLED_TEST_DATA', '')
    if not root:
        pytest.skip('AT1_INSTALLED_TEST_DATA selects a read-only imported retail tree')
    layout = Path(root) / 'disc.at1layout'
    invoke([executable, 'retail-directory', native(layout), '-', '-'],
           env=run_win_env(tmp_path) if WIN_CXX else None)


@pytest.mark.skipif(os.name == 'nt', reason='requires sparse fixture on the WSL or Linux filesystem')
@pytest.mark.parametrize('group', ['before-special', 'special', 'after-special'])
def test_retail_admission_keeps_first_row_error(executable, package, group):
    retail = os.environ.get('AT1_INSTALLED_TEST_DATA', '')
    if not retail:
        pytest.skip('AT1_INSTALLED_TEST_DATA supplies the byte-authenticated layout index')
    _, raw, _ = package
    root = raw.parent / 'retail-layout-fixture'
    root.mkdir()
    layout = root / 'disc.at1layout'
    index = (Path(retail) / layout.name).read_bytes()
    assert hashlib.sha256(index).hexdigest() == '392eca23b035d0d59a230e77fe0a9cbfba685313293e8ba7ca0edc80f522bcba'
    layout.write_bytes(index)
    rows = [line.split('\t') for line in index.decode('ascii').splitlines()[2:]]
    special = next(i for i, row in enumerate(rows) if row[3] == 'assets/RPK.BIN')
    short, missing = {'before-special': (3, 7), 'special': (special, special + 2),
                      'after-special': (special + 3, special + 5)}[group]
    for i, (_, size, _, name) in enumerate(rows):
        if i != missing:
            part = root / name
            part.parent.mkdir(parents=True, exist_ok=True)
            # Match the index without copying any retail component content.
            with part.open('xb') as f:
                f.truncate(int(size) - (i == short))
    # The C++ witness also starts with a valid disc and checks that no old or
    # partial disc is visible after the refusal.
    result = witness(executable, 'reject-installed', layout, raw)
    assert f'AT1LAY01: {rows[short][3]}: AT1LAY01: component file size mismatch'.encode() in result.stderr


def named_package(root):
    # No PVD, ISO root or file records: only the admitted index names these
    # components. A sector-based bootstrap cannot pass this fixture.
    cnf = b'BOOT2 = cdrom0:\\SLPS_256.04;1\r\n'
    elf = b'\x7fELF\x01\x01\x01'.ljust(61, b'\x7c')
    files = {0: ('_disc/gap-0.bin', bytes(20 * SECTOR)),
             20 * SECTOR: ('system/SYSTEM.CNF', cnf),
             20 * SECTOR + len(cnf): ('_disc/gap-1.bin', bytes(SECTOR - len(cnf))),
             21 * SECTOR: ('boot.elf', elf),
             21 * SECTOR + len(elf): ('_disc/gap-2.bin', bytes(SECTOR - len(elf))),
             22 * SECTOR: ('assets/RPK.BIN', bytes(SECTOR))}
    rows = []
    for offset, (name, data) in files.items():
        path = root / name
        path.parent.mkdir(exist_ok=True)
        path.write_bytes(data)
        rows.append([offset, len(data), hashlib.sha256(data).hexdigest(), name])
    layout = root / 'disc.at1layout'
    layout.write_bytes(layout_bytes(23 * SECTOR, rows))
    return layout, rows


@pytest.mark.parametrize('mode', ['boot-explicit', 'boot-auto'])
def test_direct_boot_uses_original_guest_identity(executable, package, mode):
    _, raw, _ = package
    layout, _ = named_package(raw.parent / 'данные с пробелами')
    witness(executable, mode, layout, raw)


@pytest.mark.parametrize('case', ['iso', 'iso-as-layout', 'pak', 'pak-as-layout',
                                  'layout-as-iso', 'missing', 'pak-only', 'bad-boot2'])
def test_boot_refuses_missing_or_unsupported_data(executable, package, case):
    layout, raw, rows = package
    boot = layout.parent / 'boot.elf'
    candidate = layout
    mode = 'boot-reject-explicit'
    if case == 'iso':
        candidate = raw
    elif case == 'iso-as-layout':
        shutil.copyfile(raw, layout)
    elif case in {'pak', 'pak-as-layout', 'pak-only'}:
        candidate = layout if case == 'pak-as-layout' else layout.with_suffix('.at1pak')
        candidate.unlink(missing_ok=True)
        game_data.write_pak(raw, candidate)
        if case == 'pak-only':
            layout.unlink()
            mode = 'boot-reject-auto'
    elif case == 'layout-as-iso':
        candidate = layout.with_name('renamed.iso')
        layout.rename(candidate)
    elif case == 'missing':
        layout.unlink()
        mode = 'boot-reject-auto'
    else:
        candidate, rows = named_package(layout.parent)
        path = layout.parent / 'system/SYSTEM.CNF'
        data = path.read_bytes()
        assert b'BOOT2' in data
        path.write_bytes(data.replace(b'BOOT2', b'OTHER', 1))
    witness(executable, mode, candidate, raw, boot)


@pytest.mark.parametrize('fault', ['unmapped', 'unindexed-rpk', 'unaligned', 'duplicate-boot2'])
def test_installed_rejects_incoherent_roster_or_boot(executable, package, fault):
    original_layout, raw, _ = package
    layout, rows = named_package(original_layout.parent)
    root = layout.parent
    mode = 'reject-installed'
    if fault == 'unmapped':
        (root / 'assets/RPK.BIN').replace(root / 'unmapped.bin')
        rows[-1][3] = 'unmapped.bin'
    elif fault == 'unindexed-rpk':
        # An existing but unindexed file has no authority.
        shutil.copyfile(root / 'assets/RPK.BIN', root / '_disc/gap-3.bin')
        rows[-1][3] = '_disc/gap-3.bin'
    elif fault == 'unaligned':
        rows[-2][1] += 1
        rows[-1][0] += 1
        rows[-1][1] -= 1
        gap = root / rows[-2][3]
        gap.write_bytes(gap.read_bytes() + b'X')
        rpk = root / rows[-1][3]
        rpk.write_bytes(rpk.read_bytes()[1:])
    else:
        cnf = (root / 'system/SYSTEM.CNF').read_bytes() * 2
        (root / 'system/SYSTEM.CNF').write_bytes(cnf)
        rows[1][1] = len(cnf)
        rows[2][0] = rows[1][0] + len(cnf)
        rows[2][1] = rows[3][0] - rows[2][0]
        (root / rows[2][3]).write_bytes(bytes(rows[2][1]))
        mode = 'boot-reject-explicit'
    layout.write_bytes(layout_bytes(23 * SECTOR, rows))
    witness(executable, mode, layout, raw)


@pytest.mark.parametrize('case', ['raw-with-suffix', 'unknown-family', 'unknown-version', 'gap', 'overlap',
                                  'duplicate', 'size', 'trailing-lf', 'crlf', 'sha', 'traversal', 'device',
                                  'missing', 'logical-cap', 'index-cap', 'extent-cap', 'directory', 'decimal'])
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
        if case == 'gap':
            rows[1][0] += 1
        if case == 'overlap':
            rows[1][0] -= 1
        if case == 'duplicate':
            rows[1][3] = rows[0][3].upper()
        if case == 'size':
            (layout.parent / 'boot.elf').write_bytes(b'short')
        if case == 'sha':
            rows[1][2] = 'A' * 64
        if case == 'traversal':
            rows[1][3] = '_disc/../boot.elf'
        if case == 'device':
            rows[1][3] = 'system/AUX.dat'
        if case == 'decimal':
            rows[1][0] = '0' + str(rows[1][0])
        if case == 'missing':
            (layout.parent / 'boot.elf').unlink()
        if case == 'directory':
            (layout.parent / 'boot.elf').unlink()
            (layout.parent / 'boot.elf').mkdir()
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
        part = layout.parent / 'boot.elf'
        outside = raw.parent / 'outside.elf'
        part.rename(outside)
        part.symlink_to(outside)
    elif location == 'ancestor':
        directory = layout.parent / 'assets'
        outside = raw.parent / 'outside-assets'
        directory.rename(outside)
        directory.symlink_to(outside, target_is_directory=True)
    elif location == 'index':
        outside = layout.with_name('index.txt')
        layout.rename(outside)
        layout.symlink_to(outside)
    else:
        part = layout.parent / 'boot.elf'
        part.unlink()
        os.mkfifo(part)
    witness(executable, 'reject', layout, raw)


@pytest.mark.skipif(os.name == 'nt', reason='requires sparse fixture on the WSL or Linux filesystem')
def test_sparse_component_across_4_gib(executable, tmp_path):
    layout, part = tmp_path / 'disc.at1layout', tmp_path / 'sparse.bin'
    size = (1 << 32) + 2 * SECTOR
    with part.open('wb') as f:
        # Reuse the real primary volume descriptor but omit the second layer.
        image = iso_bytes()
        struct.pack_into('<I', image, 16 * SECTOR + 80, size // SECTOR)
        f.write(memoryview(image)[:40 * SECTOR])
        f.seek((1 << 32) - 3)
        f.write(b'large-LB')
        f.truncate(size)
    layout.write_bytes(layout_bytes(size, [(0, size, ZERO_SHA, part.name)]))
    witness(executable, 'large', layout, part)


def test_runtime_mirrors_match():
    for name, folder in [('at1_game_data_layout.hpp', 'include'), ('at1_game_data_layout.cpp', 'src')]:
        assert (ROOT / 'native' / name).read_bytes() == (RUNTIME / folder / name).read_bytes()
