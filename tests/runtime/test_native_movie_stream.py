"""Compare production EE movie RPCs with bounded reads from the owner's ISO."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import os
import subprocess

import pytest

from test_component_disc_reader import SECTOR, layout_bytes, named_package
from test_native_file_io import RUNTIME, compile_fixture

sys.path.insert(0, str(RUNTIME.parents[2] / 'tools'))
from build_component_data import _disc_plan
from build_game_data import ISO_BYTES, ISO_SHA256

pytestmark = pytest.mark.skipif(sys.platform != 'linux' or sys.maxsize < (1 << 32),
                                reason='Linux 64-bit pread/logical-reader link wrappers')

# Captured from the opening of the retail ELF, not guessed chunk geometry.
OPENING = 'movies/AT_OP01.SFD'
REQUESTS = [(1804251, 365, 0x0143AE80), (1804616, 74, 0x0143AE80),
            (1804690, 77, 0x0145FE80), (1804767, 75, 0x01486680),
            (1804842, 89, 0x014ABE80), (1804931, 51, 0x014D8680),
            (1804982, 74, 0x0143B680), (1805056, 78, 0x01460680)]
OPENING_PREFIX_SHA256 = '6e8f504ea7da09848ceac8d1775809f7fc9ff3797c1244b748a625915a9e5525'
EE_BYTES = 32 << 20
DST = 0x180000


@pytest.fixture(scope='module')
def movie_stream(tmp_path_factory):
    return compile_fixture(tmp_path_factory, 'native-movie-stream', 'native_movie_stream_cpu.cpp',
                           [RUNTIME / 'src/iop/cdvdfsv.cpp'],
                           ['-Wl,--wrap=pread', '-Wl,--wrap=_ZN3ps23at14data6Layout4readEmPvm'])


def run(executable, root, tmp, searches, packets, oracle):
    plan = tmp / 'movie-plan.txt'
    expected = tmp / 'expected.bin'
    with plan.open('w', encoding='ascii') as text, expected.open('wb') as data:
        print(len(searches), file=text)
        for search in searches:
            print(*search, file=text)
        for sector, count, dest, physical, compatibility, fail in packets:
            print(sector, count, dest, len(physical), len(compatibility), fail, file=text)
            for piece in physical + compatibility:
                print(*piece, file=text)
            n = min(count * SECTOR, EE_BYTES - (dest & (EE_BYTES - 1)))
            chunk = oracle(sector * SECTOR, n)
            assert len(chunk) == n
            data.write(chunk)
    env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
    result = subprocess.run([executable, root, plan, expected], env=env, capture_output=True, text=True, timeout=60)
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
    # Valid view with a plausible movie name, but only a self-reported retail digest.
    layout.write_bytes(layout_bytes(start + len(payload), rows, ISO_SHA256))
    result = run(movie_stream, tmp_path, tmp_path, [('MOVIE/AT_OP01.SFD', 23, len(payload))],
                 [(23, 1, DST, [(path, 0, len(payload))], [(start, len(payload))], 0)],
                 lambda offset, size: payload[offset - start:offset - start + size])
    assert result == '1 EE packets checked; 0 used no logical-disc byte reads'


def stamp(path):
    st = path.stat()
    return st.st_size, st.st_mtime_ns, st.st_mode


def test_retail_movie_family_and_captured_opening_rpcs(movie_stream, tmp_path):
    root = os.environ.get('AT1_INSTALLED_TEST_DATA', '')
    iso = os.environ.get('AT1_MOVIE_TEST_ISO', '')
    if not root or not iso:
        pytest.skip('set AT1_INSTALLED_TEST_DATA and AT1_MOVIE_TEST_ISO to private retail inputs')
    root, iso = Path(root), Path(iso)
    installed = root / 'disc.at1layout'
    assert hashlib.sha256(installed.read_bytes()).hexdigest() == '392eca23b035d0d59a230e77fe0a9cbfba685313293e8ba7ca0edc80f522bcba'
    assert iso.stat().st_size == ISO_BYTES
    with iso.open('rb') as original:
        original_stamp = stamp(iso)

        def oracle(offset, length):
            return os.pread(original.fileno(), length, offset)

        # ISO directory records, independently of the installed index/handles.
        extents = _disc_plan(oracle, ISO_BYTES)
        movies = [part for part in extents if part.path.startswith('movies/')]
        assert len(movies) == 102 and all(part.path.endswith('.SFD') and part.size % SECTOR == 0 for part in movies)
        opening = next(part for part in movies if part.path == OPENING)
        first, end = opening.offset // SECTOR, (opening.offset + opening.size) // SECTOR
        assert (first, opening.size) == (1804251, 67063808)
        assert oracle(opening.offset, 4) == b'\x00\x00\x01\xba'  # MPEG program-stream pack
        n = sum(count for _, count, _ in REQUESTS) * SECTOR
        assert hashlib.sha256(oracle(opening.offset, n)).hexdigest() == OPENING_PREFIX_SHA256
        searches = [(r'MoViE\At_Op01.SfD;1', first, opening.size),
                    ('MOVIE/NO_SUCH.SFD', 0, 0), ('MOVIE/../AT_OP01.SFD', 0, 0),
                    ('host0:MOVIE/AT_OP01.SFD', 0, 0), ('MOVIE/AT_OP01.SFD;2', 0, 0)]
        for part in movies:
            if part is not opening:
                searches.append(('MOVIE/' + part.path.removeprefix('movies/') + ';1', part.offset // SECTOR, part.size))
        packets = []

        def add(sector, count, dest=DST, fail=0):
            offset, limit = sector * SECTOR, (sector + count) * SECTOR
            sources, logical = [], []
            for part in extents:
                start, stop = max(offset, part.offset), min(limit, part.offset + part.size)
                if start >= stop:
                    continue
                sources.append((part.path, start - part.offset, stop - start))
                if part not in movies:
                    logical.append((start, stop - start))
            assert sum(length for _, _, length in sources) == count * SECTOR
            if fail:
                assert len(sources) == fail  # verify the successful prefix plus the failed last read
            packets.append((sector, count, dest, sources, logical, fail))

        for request in REQUESTS:
            add(*request)
        for part in movies:
            add(part.offset // SECTOR, 1)  # all names, including nested SFDs
        add(first - 1, 2)                 # previous SFD tail + opening head
        add(end - 1, 2)                   # opening tail + genuine gap sector
        add(end, 1)                       # exact EOF is not part of the opening
        add(movies[0].offset // SECTOR - 1, 2)   # non-movie prefix + movie head
        add(first, 1, EE_BYTES - 17)      # stage the full read even when EE is clipped
        add(first, 1, EE_BYTES - 17, fail=1)
        add(first - 1, 2, fail=2)         # successful previous SFD must not leak if next SFD is short
        add(end - 1, 2, fail=2)           # successful movie tail must not leak if compatibility gap is short
        touched = {installed, *(root / part.path for part in movies)}
        touched.update(root / path for _, _, _, pieces, _, _ in packets for path, _, _ in pieces)
        before = {path: stamp(path) for path in touched}
        result = run(movie_stream, root, tmp_path, searches, packets, oracle)
        assert result == '118 EE packets checked; 114 used no logical-disc byte reads'
        print(result)
        print(f'Captured opening requests: {n} bytes, SHA-256 {OPENING_PREFIX_SHA256}')
        assert {path: stamp(path) for path in touched} == before and stamp(iso) == original_stamp
