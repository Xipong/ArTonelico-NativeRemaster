#!/usr/bin/env python3
"""Offscreen Vulkan readback of the complete GS raster and raster_native shaders.

From the project root, in an environment with wgpu-py 0.32.0 and the pinned
wgpu-native v29.0.1.1 SDK (set WGPU_LIB_PATH to the SDK's shared library):
    agent-storage run --task gs-native-raster -- agent-python -B tests/run_dense_native_raster_wgpu.py
Tests real GS VRAM swizzles, logical tile records and ordered draws; no retail
input. The wgpu wheel can be extracted into AGENT_OBJ_DIR and added to
PYTHONPATH for this run instead of installing it.
"""
from pathlib import Path
import hashlib
import json
import os
import struct
import subprocess

import numpy as np

from test_pc_scene_sprite_owner import scope

ROOT = Path(__file__).resolve().parents[1]
GS = ROOT / 'upstream/runtime/runtime/src/gs'
L, H = 32, 19
FRAME = (77, 121, 209, 255)
FOG = (53, 151, 231)
VERTICES = ((1.25, 0.25), (30.75, 3.125), (4.875, 17.875))
PAD = 0xDEADBEEF
PAL = [(35 + i * 9, 211 - i * 7, 91 + i * 5, (i & 1) * 128) for i in range(16)]


def packed(rgba):
    return sum(v << (8 * n) for n, v in enumerate(rgba))


def packed16(rgba):
    r, g, b, a = rgba
    return (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10) | ((a >> 7) << 15)


def unpack16(c):
    return tuple((c >> n & 31) * 8 for n in (0, 5, 10)) + (128 if c & 32768 else 0,)


def fbits(x):
    return struct.unpack('<I', struct.pack('<f', x))[0]


def xy(x, y):
    return x | y << 16


def cross(a, b, x, y):
    return (b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0])


def swizzles(work):
    gs = (GS / 'gs.cpp').read_text()
    a, b = gs.index('std::uint32_t g_off32['), gs.index('void raise(std::uint32_t bit)')
    src = work / 'swizzles.cpp'
    src.write_text('''#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
constexpr unsigned kMemorySize=4u<<20; std::uint8_t g_memory[kMemorySize];
''' + gs[a:b] + scope(gs, 'void swizzle_tables(') + '''
int main(){build_tables(); std::vector<std::uint32_t> v; swizzle_tables(v);
return std::fwrite(v.data(), sizeof(v[0]), v.size(), stdout) != v.size();}
''')
    tool = work / 'swizzles'
    subprocess.run([os.getenv('CXX', 'c++'), '-std=c++20', '-O1', src, '-o', tool], check=True)
    return np.frombuffer(subprocess.check_output([tool]), '<u4')


FORMATS = {0: (0, 6, 5, 0, 0, 0xffffffff), 1: (0, 6, 5, 0, 0, 0xffffff),
           2: (4096, 6, 6, 2, 0, 65535), 10: (8192, 6, 6, 2, 0, 65535),
           20: (28672, 7, 7, 3, 1, 15), 0x30: (2048, 6, 5, 0, 0, 0xffffffff),
           0x31: (2048, 6, 5, 0, 0, 0xffffff), 0x32: (12288, 6, 6, 2, 0, 65535),
           0x3a: (16384, 6, 6, 2, 0, 65535)}


def fmt(psm, base):
    table, xs, ys, lanes, nibble, mask = FORMATS[psm]
    return [base, 1, table, xs | ys << 4 | lanes << 8 | nibble << 10, mask]


def loc(tables, psm, base, x, y):
    # All fixture formats fit in their first page.
    table, xs, _, lanes, nibble, mask = FORMATS[psm]
    entry = int(tables[table + (y << xs) + x])
    byte = base + (entry >> nibble)
    return byte // 4, (byte & lanes) * 8 + (entry & nibble) * 4, mask


def put(vram, location, value):
    word, shift, mask = location
    vram[word] = (int(vram[word]) & ~(mask << shift)) | (value << shift)


def seed(x, y, psm):
    c = (40 + x * 3, 96 + y * 5, 37 + x + y, 53 if (x ^ y) & 1 else 215)
    return packed(c) if psm <= 1 else packed16(c)


def tex_index(x, y):
    return (x * 3 + y * 5) & 15


def arena(psm, tex_psm, sparse):
    # Distinct noncommutative entries in the same packed per-tile list.
    tiles = [(1, 1), (0, 0), (1, 0), (0, 1)]
    if sparse:
        del tiles[0]
    refs = [n for _, ty in tiles for n in ((0, 1, 2) if ty == 0 else (0, 1))]
    data = []
    cursor = 0
    for tx, ty in tiles:
        data.extend([xy(tx, ty), cursor])
        cursor += 3 if ty == 0 else 2
    data.extend([0, cursor])
    lists = len(data)
    refs += [0] * (len(refs) & 1)
    data += [xy(refs[i], refs[i + 1]) for i in range(0, len(refs), 2)]
    prims = len(data)
    r = [0] * 28
    r[2:4] = [xy(2, 1), xy(30, 17)]
    r[4:11] = [fbits(v) for p in VERTICES for v in p] + [fbits(1 / cross(*VERTICES[:2], *VERTICES[2]))]
    r[12:15] = [packed(FRAME)] * 3
    data += r
    for n in (1, 2):
        r = [0] * 28
        r[:4] = [n, 1, 0, xy(L - 1, H - 1 if n == 1 else 15)]
        r[4:8] = [fbits(v) for v in (0, 0, L, 20)]
        r[11] = 173 << 8
        r[15:21] = [fbits(v) for v in (6, 6, 1, 6 + 4 * L, 86, 1)]
        data += r
    setups = len(data)
    for n in (0, 1, 2):
        s = [0] * 40
        s[:8] = [2048, 0, 1, psm, 0, 0, 0, 0]
        s[10:12] = [xy(0, L - 1), xy(0, H - 1)]
        s[23:25] = [0xffffffff, 0xffffffff]
        s[30:35] = fmt(psm, 0)
        if n:
            # DECAL/TCC FST, fog, ALWAYS+ZMSK, (Cs-Cd)*As/128+Cd or
            # (Cs-Cd)*Ad/128+Cd. The second pass preserves destination A1.
            s[0] |= 2 | 4 | 8 | 16 | 32 | 512 | 8192
            s[7] = (1 << 8) | (1 << 14) | ((n - 1) << 16) | (1 << 18) | (1 << 20)
            s[14:18] = [tex_psm, 3 | 3 << 8, 2, 3]
            s[20:23] = [96 | 160 << 8, packed((*FOG, 0)), 1]
            s[25:30] = fmt(tex_psm, 8192)
        if n == 2:
            s[4] = 0x80000000
            s[10:12] = [xy(8, 24), xy(2, 15)]
            if psm != 1:
                s[0] |= 128 | 256  # destination alpha test, require A1=1
        data += s
    return data, [0, prims, setups, len(tiles), lists, 0, 0, 0, 0, 0xffffffff, 0xffffffff]


def reference(w, h, stride, psm, sparse):
    expected = np.full((h, stride), PAD, dtype='<u4')
    initial = expected.copy()
    edge_changes = 0
    for ny in range(h):
        cy = (ny + .5) * H / h
        y, py = int(cy), cy - .5
        for nx in range(w):
            cx = (nx + .5) * L / w
            x, px = int(cx), cx - .5
            old = seed(x, y, psm)
            initial[ny, nx] = old
            if sparse and x >= 16 and y >= 16:
                expected[ny, nx] = old
                continue
            def inside(sx, sy):
                return 2 <= x <= 30 and 1 <= y <= 17 and all(
                    cross(a, b, sx, sy) > 0 for a, b in zip(VERTICES, VERTICES[1:] + VERTICES[:1]))
            def frame(rgb, alpha):
                return packed((*rgb, old >> 24)) if psm == 1 else packed16((*rgb, alpha))
            covered = inside(px, py)
            edge_changes += covered != inside(x, y)
            if covered:
                old = frame(FRAME[:3], FRAME[3])
            u = int(0.375 + min(L - 1, max(0, px)) * .25) & 7
            v = int(0.375 + min(19, max(0, py)) * .25) & 7
            r, g, b, abit = unpack16(packed16(PAL[tex_index(u, v)]))
            a = 160 if abit else 96
            src = tuple((173 * c + 82 * f) >> 8 for c, f in zip((r, g, b), FOG))
            for n in (1, 2):
                dst = tuple(old >> s & 255 for s in (0, 8, 16)) + (128,) if psm == 1 else unpack16(old)
                if n == 2 and (not (8 <= x <= 24 and 2 <= y <= 15) or not dst[3]):
                    continue
                factor = a if n == 1 else dst[3]
                rgb = tuple(max(0, min(255, ((s - d) * factor >> 7) + d)) for s, d in zip(src, dst))
                old = frame(rgb, a if n == 1 else dst[3])
            expected[ny, nx] = old
    return initial, expected, edge_changes


DEPTH_TRI = ((1.25, 9.875), (30.75, 10.375), (4.875, 17.875))
DEPTH_GRADIENT = (177.0, 93.25)


def depth_arena(psm, zpsm):
    zmax = FORMATS[zpsm][-1]
    z0 = zmax - 4096
    prims, setups = [], []

    def draw(y, color, z, ztst=1, *, left=0, right=L, end=None, flags=512,
             afail=None, aref=10, fbmsk=0, tri=False):
        zte, ate, colclamp = 512, 64, 2048
        # ATE enables LESS. Most test rows deliberately fail against 10.
        s = [0] * 40
        s[:9] = [flags | colclamp | (ate if afail is not None else 0), 0, 1, psm,
                 fbmsk, 32, zpsm, (ztst << 8) | ((2 | afail << 4) if afail is not None else 0), aref]
        assert flags & zte or ztst == 0
        s[10:12] = [xy(0, L - 1), xy(0, H - 1)]
        s[23:25] = [zmax, 0xffffffff]
        s[30:35], s[35:40] = fmt(psm, 0), fmt(zpsm, 8192)
        r = [0] * 28
        end = end if end is not None else y + 1
        r[:4] = [len(setups), int(not tri), xy(left, y), xy(right - 1, end - 1)]
        if tri:
            r[4:11] = [fbits(v) for p in DEPTH_TRI for v in p] + [fbits(1 / cross(*DEPTH_TRI[:2], *DEPTH_TRI[2]))]
            r[25:27] = [fbits(d) for d in DEPTH_GRADIENT]
        else:
            r[4:8] = [fbits(v) for v in (left, y, right - left, end - y)]
        r[12:15] = [packed(color)] * 3
        r[24] = z
        prims.append(r)
        setups.append(s)

    reject = (251, 1, 251, 230)
    draw(0, reject, z0+200, 0, right=16)
    draw(0, (47, 39, 221, 17), z0+200, 0, left=16, flags=0)  # ZTE off
    draw(1, reject, z0+220)
    draw(1, reject, z0+219, 3)
    draw(1, (199, 82, 36, 201), z0+220, 2, flags=512|32)  # equality with ZMSK
    draw(1, reject, z0+220, 3)
    draw(2, reject, z0+180, 3, afail=0)  # KEEP
    draw(3, (71, 145, 51, 199), z0+180, 3, afail=1)  # FB_ONLY
    draw(4, reject, z0+230, 3, afail=2)  # ZB_ONLY
    draw(4, reject, z0+229, 3)
    draw(5, (99, 77, 201, 235), z0+180, 3, flags=512|4096, afail=3)  # RGB_ONLY
    draw(6, reject, z0+190, 3, flags=512|32, afail=2)  # ZB_ONLY + ZMSK
    draw(6, reject, z0+69, 3, afail=1)  # failing Z still rejects alpha-fail FB_ONLY
    draw(7, (127, 209, 23, 15), z0+200, flags=512|32|4096, fbmsk=0x0000ff00)
    draw(7, reject, z0+189, 3, flags=512|128|256, right=16, afail=2)
    draw(7, reject, z0+190, 3, flags=512|128, left=16, afail=2)
    draw(8, (167, 19, 136, 227), min(0xffffffff, zmax+31))  # clamp at the format max
    draw(9, (23, 132, 177, 201), z0+180, 3, afail=0, aref=250)  # alpha passes: write both
    draw(10, (205, 123, 87, 165), z0+200, 3, left=2, right=31, end=18, tri=True)
    draw(10, (42, 193, 137, 101), z0+258, 3, left=2, right=31, end=18)

    data, refs = [], []
    tiles = [(1, 1), (0, 0), (1, 0), (0, 1)]
    for tx, ty in tiles:
        data.extend([xy(tx, ty), len(refs)])
        refs.extend(i for i, r in enumerate(prims)
                    if (r[2] & 65535) // 16 <= tx <= (r[3] & 65535) // 16 and
                    (r[2] >> 16) // 16 <= ty <= (r[3] >> 16) // 16)
    data.extend([0, len(refs)])
    lists = len(data)
    refs += [0] * (len(refs) & 1)
    data.extend(xy(a, b) for a, b in zip(refs[::2], refs[1::2]))
    prim_base = len(data)
    data.extend(v for r in prims for v in r)
    setup_base = len(data)
    data.extend(v for s in setups for v in s)
    return data, [0, prim_base, setup_base, len(tiles), lists, 0, 0, 0, 0, 0xffffffff, 0xffffffff]


def depth_reference(w, h, stride, depth_base, psm, zpsm):
    zmax = FORMATS[zpsm][-1]
    z0 = zmax - 4096
    initial = np.full(depth_base + h * stride, PAD, dtype='<u4')
    expected = initial.copy()
    cells = {}
    for ny in range(h):
        cy = (ny + .5) * H / h
        y, py = int(cy), cy - .5
        for nx in range(w):
            cx = (nx + .5) * L / w
            x, px = int(cx), cx - .5
            i = ny * stride + nx
            old = seed(x, y, psm)
            spare = (181 + (x+y) % 31) << 24 if zpsm == 0x31 else 0
            initial[i], initial[depth_base+i] = old, spare | (z0+70)
            rgba, z = None, z0+70
            if y == 0 and x >= 16:
                rgba = (47, 39, 221, 17)
            elif y == 1:
                rgba, z = (199, 82, 36, 201), z0+220
            elif y == 3:
                rgba = (71, 145, 51, 199)
            elif y == 4:
                z = z0+230
            elif y == 5:
                rgba = (99, 77, 201, old >> 24 if psm <= 1 else unpack16(old)[3])
            elif y == 7:
                rgba = (127, 96 + y*5, 23, 143)
                if psm != 1 and x < 16:
                    z = z0+189
            elif y == 8:
                rgba, z = (167, 19, 136, 227), zmax
            elif y == 9:
                rgba, z = (23, 132, 177, 201), z0+180
            elif 10 <= y <= 17 and 2 <= x <= 30:
                a, b, c = DEPTH_TRI
                e0, e1, e2 = cross(a, b, px, py), cross(b, c, px, py), cross(c, a, px, py)
                if min(e0, e1, e2) > 0:
                    z = z0+200 + int((e2*DEPTH_GRADIENT[0] + e0*DEPTH_GRADIENT[1]) / cross(a, b, *c))
                    rgba = (205, 123, 87, 165)
                if z < z0+258:
                    rgba, z = (42, 193, 137, 101), z0+258
                cells.setdefault((x, y), set()).add(rgba)
            word = old
            if rgba is not None:
                word = (packed((*rgba[:3], old >> 24)) if psm == 1 else
                        packed(rgba) if psm == 0 else packed16(rgba))
            expected[i], expected[depth_base+i] = word, spare | z
    return initial, expected, sum(len(cs) > 1 for cs in cells.values())


def zero_clear_arena(psm, mixed_high):
    # Shared packed words exercise both halfwords and distinguish a zero
    # ordinal from the first slot of a tile whose list starts with a later draw.
    mixed, clear = (1, 0, (0, 1, 2)), (0, 1, (0,))
    middle = (mixed, clear) if mixed_high else (clear, mixed)
    tiles = ((0, 0, (0,)), *middle, (1, 1, (3,)))
    data, refs = [], []
    for tx, ty, ordinals in tiles:
        data.extend([xy(tx, ty), len(refs)])
        refs.extend(ordinals)
    data.extend([0, len(refs)])
    lists = len(data)
    data.extend(xy(a, b) for a, b in zip(refs[::2], refs[1::2]))
    prims = len(data)
    rects = [(0, 0, L, H, (0, 0, 0, 0)), (16, 0, L, 8, FRAME),
             (20, 4, L, 12, (*FOG, 128)), (16, 16, L, H, (64, 184, 248, 0))]
    for x0, y0, x1, y1, rgba in rects:
        r = [0] * 28
        r[:4] = [0, 1, xy(x0, y0), xy(x1 - 1, y1 - 1)]
        r[4:8] = [fbits(v) for v in (x0, y0, x1 - x0, y1 - y0)]
        r[12:15] = [packed(rgba)] * 3
        data.extend(r)
    setups = len(data)
    s = [0] * 40
    s[:4] = [2048, 0, 1, psm]
    s[10:12] = [xy(0, L - 1), xy(0, H - 1)]
    s[23:25] = [0xffffffff, 0xffffffff]
    s[30:35] = fmt(psm, 0)
    data.extend(s)
    return data, [0, prims, setups, len(tiles), lists, 0, 0, 0, 0, 0xffffffff, 0xffffffff], rects


def run(tables, shader):
    os.environ['WGPU_BACKEND_TYPE'] = 'Vulkan'
    import wgpu  # pyright: ignore[reportMissingImports]
    from wgpu.backends.wgpu_native._ffi import lib_version_info  # pyright: ignore[reportMissingImports]

    expected_sdk = json.loads((ROOT / 'tests/vendor/wgpu-native/manifest.json').read_text())['wgpu_native']['tag']
    assert 'v' + '.'.join(map(str, lib_version_info)) == expected_sdk, lib_version_info
    adapter = wgpu.gpu.request_adapter_sync(power_preference='low-power')
    assert adapter.info['backend_type'] == 'Vulkan', adapter.info
    print('ADAPTER', dict(adapter.info), flush=True)
    device = adapter.request_device_sync(required_limits={'max-storage-buffers-per-shader-stage': 8})
    module = device.create_shader_module(code=shader)
    types = ('storage', 'read-only-storage', 'uniform', 'read-only-storage',
             'storage', 'storage', 'read-only-storage', 'storage')
    layout = device.create_bind_group_layout(entries=[
        {'binding': i, 'visibility': wgpu.ShaderStage.COMPUTE,
         'buffer': {'type': t, 'has_dynamic_offset': i == 2, 'min_binding_size': 256 if i == 2 else 0}}
        for i, t in enumerate(types)])
    pl = device.create_pipeline_layout(bind_group_layouts=[layout])
    constants = {'SCALE': 1, 'TILE': 16, 'HAS_HD': True, 'HAS_EXACT_RT': True}
    pipes = {entry: device.create_compute_pipeline(layout=pl, compute={
        'module': module, 'entry_point': entry, 'constants': constants})
        for entry in ('raster', 'raster_native')}

    def dispatch(entry, mem, params, data, clut, initial, *, clear=False):
        params = np.array((*params, *([0] * (64 - len(params)))), dtype='<u4')
        values = (mem, tables, params, np.array(data, dtype='<u4'), clut, initial, b'\0'*4, b'\0'*4)
        buffers = [device.create_buffer_with_data(data=a, usage=(
            wgpu.BufferUsage.UNIFORM if i == 2 else wgpu.BufferUsage.STORAGE | wgpu.BufferUsage.COPY_SRC |
            (wgpu.BufferUsage.COPY_DST if i == 5 and clear else 0)))
            for i, a in enumerate(values)]
        group = device.create_bind_group(layout=layout, entries=[
            {'binding': i, 'resource': {'buffer': b}} for i, b in enumerate(buffers)])
        enc = device.create_command_encoder()
        if clear:
            enc.clear_buffer(buffers[5])
        p = enc.begin_compute_pass()
        p.set_pipeline(pipes[entry]); p.set_bind_group(0, group, [0]); p.dispatch_workgroups(params[3]); p.end()
        device.queue.submit([enc.finish()])
        def read(i, shape):
            return np.frombuffer(device.queue.read_buffer(buffers[i]), '<u4').reshape(shape)
        return read(0, mem.shape), read(5, initial.shape)

    for psm, tex_psm in ((2, 20), (10, 20), (1, 10)):
        mem = np.full(4096, 0x726D3041, dtype='<u4')
        clut = np.full(1024, 0x17, dtype='<u4')
        clut[512 + 3*16:512 + 4*16] = [packed16(c) for c in PAL]
        for y in range(8):
            for x in range(8):
                i = tex_index(x, y)
                put(mem, loc(tables, tex_psm, 8192, x, y), i if tex_psm == 20 else packed16(PAL[i]))
        for y in range(H):
            for x in range(L):
                storage = loc(tables, psm, 0, x, y)
                if psm == 1:
                    storage = (storage[0], 0, 0xffffffff)
                put(mem, storage, seed(x, y, psm))
        for w, h, sparse in ((L, H, False), (65, 49, False), (65, 49, True), (17, 9, True)):
            stride = (w + 15) // 16 * 16
            data, params = arena(psm, tex_psm, sparse)
            initial, expected, edges = reference(w, h, stride, psm, sparse)
            params += [L, H, w, h, stride]
            after, pixels = dispatch('raster_native', mem, params, data, clut, initial)
            np.testing.assert_array_equal(after, mem, err_msg='Dense raster changed canonical VRAM')
            np.testing.assert_array_equal(pixels, expected, err_msg=f'native PSM {psm} {w}x{h} sparse={sparse}')
            if (w, h) == (L, H):
                canonical, unused = dispatch('raster', mem, params, data, clut, initial)
                assert edges == 0
                np.testing.assert_array_equal(unused, initial, err_msg='Canonical raster changed native attachment')
                for y in range(H):
                    for x in range(L):
                        word, shift, mask = loc(tables, psm, 0, x, y)
                        if psm == 1:
                            mask = 0xffffffff
                        assert (int(canonical[word]) >> shift & mask) == pixels[y, x], (psm, x, y)
                blocked = params.copy()
                blocked[6] = 1  # nonempty snapshot, never alias the native target
                _, refused = dispatch('raster_native', mem, blocked, data, clut, initial)
                np.testing.assert_array_equal(refused, initial, err_msg='Nonempty snapshot was admitted')
                bad_setups = data.copy()
                for n in range(3):
                    at = params[2] + n * 40
                    bad_setups[at] |= 512
                    bad_setups[at + 7] |= 2 << 8  # no attached plane: depth-comparing setup is not admissible
                _, refused = dispatch('raster_native', mem, params, bad_setups, clut, initial)
                np.testing.assert_array_equal(refused, initial, err_msg='Unsupported depth mode was admitted')
            else:
                assert edges > 0, 'Geometry has no distinguishable dense coverage'
            print(f'PASS frame={psm:02x} tex={tex_psm:02x} {w}x{h} stride={stride} '
                  f'sparse={sparse} triangle_subpixel_differences={edges}', flush=True)
    for psm, zpsm in ((1, 0x31), (0, 0x30), (2, 0x32), (10, 0x3a)):
        clut = np.zeros(1024, dtype='<u4')
        data, params = depth_arena(psm, zpsm)
        for w, h in ((L, H), (65, 49)):
            stride = (w + 15) // 16 * 16
            base = h * stride + 7  # offsets are words; gap + row padding must remain untouched
            initial, expected, mixed = depth_reference(w, h, stride, base, psm, zpsm)
            mem = np.full(4096, 0x726D3041, dtype='<u4')
            local = params + [L, H, w, h, stride, base]
            if (w, h) == (L, H):
                # At unity the independent expected planes also match GS's real
                # swizzled color and depth with no neighboring lane changes.
                canonical = mem.copy()
                for y in range(H):
                    for x in range(L):
                        i = y * stride + x
                        for fmt_id, bp, ix in ((psm, 0, i), (zpsm, 8192, base+i)):
                            at = loc(tables, fmt_id, bp, x, y)
                            if fmt_id in (1, 0x31):
                                at = (at[0], 0, 0xffffffff)
                            put(mem, at, int(initial[ix]))
                            put(canonical, at, int(expected[ix]))
                after, unused = dispatch('raster', mem, local, data, clut, initial)
                np.testing.assert_array_equal(after, canonical, err_msg=f'canonical PSMZ {zpsm:02x}')
                np.testing.assert_array_equal(unused, initial)
            else:
                assert mixed > 0, 'Depth result is indistinguishable from logical-pixel duplication'
            after, pixels = dispatch('raster_native', mem, local, data, clut, initial)
            np.testing.assert_array_equal(after, mem, err_msg='Native depth changed canonical VRAM')
            np.testing.assert_array_equal(pixels, expected, err_msg=f'native PSMZ {zpsm:02x} {w}x{h}')
            if psm == 1 and w == L:
                for invalid_base in (h * stride - 1, base + 1, 0xffffffff):
                    after, refused = dispatch('raster_native', mem, local[:-1] + [invalid_base], data, clut, initial)
                    np.testing.assert_array_equal(after, mem)
                    np.testing.assert_array_equal(refused, initial, err_msg=f'invalid depth base {invalid_base}')
            print(f'PASS ordered color={psm:02x} depth={zpsm:02x} {w}x{h} mixed_depth_cells={mixed}', flush=True)
    for psm in (2, 10):
        w, h, stride = 65, 49, 80
        mem = np.full(4096, 0x726D3041, dtype='<u4')
        clut = np.zeros(1024, dtype='<u4')
        initial = np.zeros((h, stride), dtype='<u4')
        initial[:, :w] = 0xffff  # stale active color; padding stays zero
        x = (2 * np.arange(w) + 1) * L // (2 * w)
        y = (2 * np.arange(h)[:, None] + 1) * H // (2 * h)
        for mixed_high in (False, True):
            data, params, rects = zero_clear_arena(psm, mixed_high)
            params += [L, H, w, h, stride, 0]
            expected = np.zeros_like(initial)
            for x0, y0, x1, y1, rgba in rects[1:]:
                expected[:, :w][(x >= x0) & (x < x1) & (y >= y0) & (y < y1)] = packed16(rgba)
            after, original = dispatch('raster_native', mem, params + [0], data, clut, initial)
            np.testing.assert_array_equal(after, mem)
            np.testing.assert_array_equal(original, expected, err_msg='p17=0 must draw ordinal zero and preserve order')
            after, fast = dispatch('raster_native', mem, params + [1], data, clut, initial, clear=True)
            np.testing.assert_array_equal(after, mem)
            np.testing.assert_array_equal(fast, original, err_msg='ordered clear differs from rendering the original list')
            print(f'PASS ordered zero-clear frame={psm:02x} mixed_first_high={mixed_high}', flush=True)
    device.destroy()


if __name__ == '__main__':
    shader = (GS / 'gpu/gs.wgsl').read_bytes()
    print('gs.wgsl sha256', hashlib.sha256(shader).hexdigest(), flush=True)
    run(swizzles(Path(os.environ['AGENT_OBJ_DIR'])), shader.decode())
