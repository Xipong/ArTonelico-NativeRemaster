"""Retail DVCI source and installed SFD transport, without starting PLAYER."""

import hashlib
import os
from pathlib import Path
import shlex
import subprocess
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from test_component_disc_reader import SECTOR, layout_bytes, named_package
from test_native_file_io import ROOT, RUNTIME, compile_fixture

sys.path.insert(0, str(ROOT / 'tools'))
from build_component_data import _disc_plan
from build_game_data import ISO_BYTES, ISO_SHA256

# Original opening CDVDFSV trace, now replayed as DVCI file reads in the same decoder buffers.
OPENING = 'movies/AT_OP01.SFD'
REQUESTS = [(1804251, 365, 0x0143AE80), (1804616, 74, 0x0143AE80),
            (1804690, 77, 0x0145FE80), (1804767, 75, 0x01486680),
            (1804842, 89, 0x014ABE80), (1804931, 51, 0x014D8680),
            (1804982, 74, 0x0143B680), (1805056, 78, 0x01460680)]
OPENING_PREFIX_SHA256 = '6e8f504ea7da09848ceac8d1775809f7fc9ff3797c1244b748a625915a9e5525'


@pytest.fixture(scope='module')
def movie_stream(tmp_path_factory):
    if sys.platform != 'linux' or sys.maxsize < (1 << 32):
        pytest.skip('Linux 64-bit pread/logical-reader link wrappers')
    return compile_fixture(tmp_path_factory, 'native-movie-stream', 'native_movie_stream_cpu.cpp',
                           [ROOT / 'native/at1_movie_file.cpp'],
                           ['-Wl,--wrap=pread', '-Wl,--wrap=_ZN3ps23at14data6Layout4readEmPvm'])


def run(executable, root, tmp, names, requests, payload):
    plan = tmp / 'movie-plan.txt'
    oracle = tmp / 'expected.bin'
    with plan.open('w', encoding='ascii') as out:
        print(len(names), file=out)
        for row in names + requests:
            print(*row, file=out)
    oracle.write_bytes(payload)
    env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
    result = subprocess.run([executable, root, plan, oracle], env=env, capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout.strip()


def test_unbound_layout_cannot_enable_movie_route(movie_stream, tmp_path):
    layout, rows = named_package(tmp_path)
    start = 23 * SECTOR
    path = 'movies/AT_OP01.SFD'
    payload = bytes(range(256)) * 8
    (tmp_path / path).parent.mkdir()
    (tmp_path / path).write_bytes(payload)
    rows.append([start, len(payload), hashlib.sha256(payload).hexdigest(), path])
    layout.write_bytes(layout_bytes(start + len(payload), rows, ISO_SHA256))
    assert run(movie_stream, tmp_path, tmp_path, [('MOVIE/AT_OP01.SFD', 0, 0)], [], b'') == (
        '1 names and 0 captured movie packets checked')


def stamp(path):
    st = path.stat()
    return st.st_size, st.st_mtime_ns, st.st_mode


def test_retail_movies_and_captured_opening(movie_stream, tmp_path):
    installed = os.environ.get('AT1_INSTALLED_TEST_DATA')
    if not installed:
        pytest.skip('set AT1_INSTALLED_TEST_DATA to the private installed layout')
    root = Path(installed)
    index = root / 'disc.at1layout'
    index_bytes = index.read_bytes()
    assert hashlib.sha256(index_bytes).hexdigest() == '392eca23b035d0d59a230e77fe0a9cbfba685313293e8ba7ca0edc80f522bcba'
    movies = {}
    for row in index_bytes.decode('ascii').splitlines()[2:]:
        offset, size, _, name = row.split('\t', 3)
        if name.startswith('movies/'):
            movies[name] = (int(offset), int(size))
    assert len(movies) == 102 and all(name.endswith('.SFD') and size % SECTOR == 0
                                     for name, (_, size) in movies.items())
    opening_offset, opening_size = movies[OPENING]
    first = opening_offset // SECTOR
    assert (first, opening_size) == (1804251, 67063808)
    names = [(r'MoViE\At_Op01.SfD;1', first, opening_size),
             ('MOVIE/NO_SUCH.SFD', 0, 0), ('MOVIE/../AT_OP01.SFD', 0, 0),
             ('host0:MOVIE/AT_OP01.SFD', 0, 0), ('MOVIE/AT_OP01.SFD;2', 0, 0)]
    names += [('MOVIE/' + name.removeprefix('movies/') + ';1', offset // SECTOR, size)
              for name, (offset, size) in movies.items() if name != OPENING]
    touched = {index, *(root / name for name in movies)}
    before = {path: stamp(path) for path in touched}
    n = sum(count for _, count, _ in REQUESTS) * SECTOR
    with (root / OPENING).open('rb') as opening:
        payload = opening.read(n)
    assert len(payload) == n and payload[:4] == b'\x00\x00\x01\xba'
    assert hashlib.sha256(payload).hexdigest() == OPENING_PREFIX_SHA256
    if iso := os.environ.get('AT1_MOVIE_TEST_ISO'):
        iso = Path(iso)
        original_stamp = stamp(iso)
        assert original_stamp[0] == ISO_BYTES
        with iso.open('rb') as original:
            oracle = lambda offset, length: os.pread(original.fileno(), length, offset)
            extents = _disc_plan(oracle, ISO_BYTES)
            assert movies == {part.path: (part.offset, part.size) for part in extents
                              if part.path.startswith('movies/')}
            assert payload == oracle(opening_offset, n)
        assert stamp(iso) == original_stamp
    requests = [(lsn - first, count, dst) for lsn, count, dst in REQUESTS]
    assert run(movie_stream, root, tmp_path, names, requests, payload) == (
        '106 names and 8 captured movie packets checked')
    assert {path: stamp(path) for path in touched} == before


def test_movie_retail_aot(raw_aot, tmp_path):
    import instrument_movie_file_units as movie

    movie.authenticate_elf(Path(os.environ['AT1_ELF']).read_bytes())
    original = (raw_aot / movie.UNIT).read_bytes()
    native = movie.translate_unit(original)
    for address, (name, _) in movie.HOOKS.items():
        anchor = f'L_{address:08X}:\n    ps2::at1_movie_file::{name}(c);\n    return;'
        assert native.count(anchor.encode()) == 1
    boot = movie.translate_boot((raw_aot / movie.BOOT_UNIT).read_bytes())
    catalog = movie.translate_catalog((raw_aot / movie.CATALOG_UNIT).read_bytes())
    assert b'ps2::disc::require_installed_game();' in boot
    assert b'L_00101A58:' not in boot and b'L_00101A9C:' not in boot
    assert b'L_003B3488:' not in native and b'L_003B3588:' not in native
    assert b'L_003B4320:' not in catalog and b'L_003B4438:' not in catalog
    with pytest.raises(ValueError, match='DVCI AOT unit drift'):
        movie.translate_unit(original + b'\n')
    units = []
    for name, body in ((movie.UNIT, native), (movie.BOOT_UNIT, boot), (movie.CATALOG_UNIT, catalog)):
        unit = tmp_path / name
        unit.write_bytes(body)
        units.append(unit)
    includes = (raw_aot, ROOT / 'native', RUNTIME / 'include', RUNTIME.parent / 'engine/include')
    compiler = shlex.split(os.environ.get('CXX', 'clang++'))
    result = subprocess.run([*compiler, '-std=c++20', '-fsyntax-only',
                             *('-I' + str(path) for path in includes), *units],
                            capture_output=True, text=True, timeout=100)
    assert result.returncode == 0, result.stdout + result.stderr
