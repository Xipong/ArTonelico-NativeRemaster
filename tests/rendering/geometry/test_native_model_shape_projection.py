"""HiP Shape geometry and material -> native MeshDraw, without a game build or GPU.

Set AT1_MODEL_GAME_DATA to the original installed component root (boot.elf and
assets/RPK.BIN). The original model is selected by name in the retail FP index;
no decoded originals or transformed outputs are written to files.
"""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]


@pytest.fixture(scope='module')
def observer(tmp_path_factory):
    binary = tmp_path_factory.mktemp('model-shape') / 'project'
    subprocess.run([
        os.environ.get('CXX', 'g++'), '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(ROOT / 'upstream/runtime/engine/include'),
        str(ROOT / 'tests/rendering/geometry/native_model_shape_projection_cpu.cpp'), '-o', str(binary),
    ], check=True, timeout=120)
    return binary


def observe(observer, shape, *args):
    return subprocess.run([str(observer), *args], input=shape, capture_output=True,
                          env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'},
                          timeout=10)


def assert_projection(result, positions, uv, rgba):
    if result.returncode != 0:
        pytest.fail(f'native geometry observer exited {result.returncode}: {result.stderr.decode(errors="replace")}')
    if len(result.stdout) != 16 + 40 * len(positions) or len(uv) != len(positions):
        pytest.fail('unexpected count of projected native corners')
    if result.stdout[:16] != struct.pack('<4f', *(v / 255 for v in rgba[:3]), rgba[3] / 128):
        pytest.fail('MeshDraw tint differs from the source material coefficient')
    for i, ((x, y, z), (u, v), actual) in enumerate(zip(positions, uv, struct.iter_unpack('<10f', result.stdout[16:]))):
        expected = struct.pack('<10f', (x + 1) / 8, -y / 8 - 0.25, z / 16 + 0.25,
                               x / 32 + z / 8 + 1, u, v, 1, 1, 1, 1)
        if actual != struct.unpack('<10f', expected):
            pytest.fail(f'projected corner {i} differs from reference')


def replace_u32(source, at, value):
    return source[:at] + struct.pack('<I', value) + source[at + 4:]


def test_shape_geometry_and_refusals(observer):
    # Two ordered triples; the duplicate position carries another UV, and the
    # positions include exact clip W=0 and W<0.
    positions = [(0, 1, -8), (2, 0, 3), (4, -1, -16),
                 (4, -1, -16), (4, 1, 1), (1, 4, 2)]
    uv = [(0, 0), (1, 0), (0, 1), (0.5, 0.25), (0.125, 0.625), (1, 1)]
    rgba = (64, 191, 255, 96)
    count = len(positions)
    chunk = struct.pack('<24I', 0x30101, 0x1000001, 0, 11 + 4*count,
                        0, 0, 0, 1, 0, (8 + 4*count)*4, 0, 1,
                        0, 1, 0, 0, 0, 0, 0, 4, 0, 0, 0, 0)
    chunk += struct.pack('<4f', *rgba) + bytes(48)
    chunk += struct.pack('<4I', 0, count*16, 0x8000180b, count)
    chunk += b''.join(struct.pack('<4f', *xyz, 0) for xyz in positions)
    chunk += bytes(count*16)
    chunk += b''.join(struct.pack('<4f', *st, 1, 0) for st in uv)
    chunk += bytes(count*16)
    assert_projection(observe(observer, chunk), positions, uv, rgba)

    descriptor = 0xa0
    stq = 0xb0 + count*32
    for corrupt in (chunk[:175], chunk[:-1], chunk + bytes(16),
                    replace_u32(chunk, 0x24, 0xffffffff),             # nested group extent
                    replace_u32(chunk, 0x3c, 1),                       # texture/packet variant
                    replace_u32(chunk, 0x4c, 3),                       # coefficient block extent
                    replace_u32(chunk, 0x60, 0x7fc00000),             # invalid tint
                    replace_u32(chunk, 0x6c, 0x43010000),             # unsupported alpha > unity
                    replace_u32(chunk, descriptor+8, 4),
                    replace_u32(chunk, descriptor+12, 0),
                    replace_u32(chunk, descriptor+12, 5),
                    replace_u32(chunk, descriptor+12, 0xffffffff),
                    replace_u32(chunk, 0xb0, 0x7fc00000),              # nonfinite position
                    replace_u32(chunk, stq, 0x7f800000),               # nonfinite UV
                    replace_u32(chunk, stq+4, 0x40000000),             # UV outside native clamp domain
                    replace_u32(chunk, stq+8, 0x40000000)):           # unsupported projective Q
        assert_refused(observe(observer, corrupt))
    for invalid in ('bad-matrix', 'overflow', 'zero-clip', '3'):
        assert_refused(observe(observer, chunk, invalid))


def assert_refused(result):
    if result.returncode != 2 or result.stdout:
        pytest.fail(f'unsupported Shape was not refused atomically: status {result.returncode}, '
                    f'{result.stderr.decode(errors="replace")}')


ORIGINALS = {
    'red': 'ff2401197869a0ea5da04d67e64df4a3cbddbd8bc866648c7964eb7552910fd2',
    'green': '140ed5f8ad9055136536ed7f3e7087804d0d1ce44f051ec733edc64e07930f1c',
    'blue': '05d033974aba0192d0529a5fc818c1eacda2de30b716d55638e6eef5a705ab71',
    'purple': '2aa0f4fee30fa2079b7fd559a8f3041447ebfa1de2583de4fd6c1673760970ef',
}


def original_models(installed):
    sys.path.insert(0, str(ROOT / 'tools'))
    try:
        from artonelico_resources import decompress_lzr, elf_segments, read_elf_index, read_fp_index
    finally:
        sys.path.pop(0)
    elf = (installed / 'boot.elf').read_bytes()
    rpk = installed / 'assets/RPK.BIN'
    assert hashlib.sha256(elf).hexdigest() == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    root, = (e for e in read_elf_index(elf, rpk.stat().st_size) if e.name == 'fpack/grathno.fp')
    segments = elf_segments(elf)

    def file_offset(va):
        return next(off + va - start for off, start, size in segments if start <= va < start + size)

    # Exact source fpack directory ordinal of grathno.fp; cross-check the name.
    name_va, table_va, count = struct.unpack_from('<3I', elf, file_offset(0x409da8 + 523 * 12))
    name_offset = file_offset(name_va)
    assert elf[name_offset:elf.index(b'\0', name_offset)].decode('ascii') == root.name
    members = {e.name: e for e in read_fp_index(elf, file_offset(table_va), count, root.size)}
    # The four source constructor rows select Micro slot 4, and the standard
    # bank table binds that slot to the program used in the header's audit.
    assert struct.unpack_from('<I', elf, file_offset(0x592d40 + 8*4))[0] == 0x3e0ff0
    scene_banks = {}
    for i in range(4):
        filename_va, bank = struct.unpack_from('<2I', elf, file_offset(0x8bc048 + i * 12))
        filename_offset = file_offset(filename_va)
        name = elf[filename_offset:elf.index(b'\0', filename_offset)].decode('ascii')
        scene_banks[Path(name).name.removesuffix('.bin')] = bank
    with rpk.open('rb') as stream:
        for color, digest in ORIGINALS.items():
            member = members[f'lw/grathno/grathno_{color}.bin.lzr']
            stream.seek(root.offset + member.offset)
            encoded = stream.read(member.size)
            assert len(encoded) == member.size
            data = decompress_lzr(encoded, maximum_size=65536)
            assert len(data) == 17456
            assert hashlib.sha256(data).hexdigest() == digest
            selected_bank = scene_banks[f'grathno_{color}']
            assert selected_bank == 4
            yield color, data, str(selected_bank)


def test_installed_original_grathnode_shape(observer):
    root = os.environ.get('AT1_MODEL_GAME_DATA')
    if not root:
        pytest.skip('AT1_MODEL_GAME_DATA not set (original installed component fixture)')
        return
    source_tints = set()
    for color, data, bank in original_models(Path(root)):
        # Resolve the named Shape registry edge in the authenticated model;
        # child 0 is the drawable chunk, child 1 is its transform metadata.
        directory_count, = struct.unpack_from('<I', data, 12)
        directory, = (struct.unpack_from('<I', data, i + 12)[0]
                      for i in range(16, 16*(directory_count-1), 16) if data[i:i+5] == b'Shape')
        draw_at, transform_at = struct.unpack_from('<I12xI', data, directory + 40)
        chunk = data[draw_at:transform_at]
        assert len(chunk) == 0x3b30
        rgba = struct.unpack_from('<4f', chunk, 0x60)
        source_tints.add(rgba)
        positions = [p[:3] for p in struct.iter_unpack('<4f', chunk[0xb0:0xb0 + 234*16])]
        assert len(positions) == 234
        for triangle in range(0, len(positions), 3):
            a, b, c = positions[triangle:triangle + 3]
            ab = [q - p for p, q in zip(a, b)]
            ac = [q - p for p, q in zip(a, c)]
            assert any(ab[i]*ac[j] != ab[j]*ac[i] for i, j in ((0, 1), (1, 2), (2, 0)))
        stq = 0xb0 + 234*32
        uvq = [p[:3] for p in struct.iter_unpack('<4f', chunk[stq:stq + 234*16])]
        # All four originals are untextured: every source STQ is (0,0,1).
        assert set(uvq) == {(0, 0, 1)}
        uv = [p[:2] for p in uvq]
        assert_projection(observe(observer, chunk, bank), positions, uv, rgba)
        if color == 'red':
            # Causal control: one source corner changes UV, not the position,
            # material or neighbors. This copy is NOT another retail asset.
            uv[75] = (0.25, 0.75)
            at = stq + 75*16
            altered = chunk[:at] + struct.pack('<2f', *uv[75]) + chunk[at+8:]
            assert_projection(observe(observer, altered, bank), positions, uv, rgba)
    assert len(source_tints) == 4
