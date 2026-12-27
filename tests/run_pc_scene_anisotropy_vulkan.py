#!/usr/bin/env python3
"""Production Vulkan renderer, prepared scene programs, no game or assets.

Run under agent-storage with agent-python, e.g. --backend vulkan-cpu.
"""
import argparse
from dataclasses import dataclass
import json
import os
from pathlib import Path
import struct
import subprocess
import sys

import numpy as np

from vulkan_test_support import COMPILER, VULKAN, require_windows_fixture, sha, windows_env, winpath

ROOT = Path(__file__).resolve().parents[1]
SHADERS = Path('upstream/runtime/core/engine/vulkan/shaders')
SIDE = 16


@dataclass(frozen=True)
class Case:
    name: str
    jacobian: tuple
    hd: bool = False
    stq: bool = False
    point: bool = False
    authored_point: bool = False
    ui: bool = False
    sprite: bool = False
    clut: bool = False
    feedback: bool = False
    af: bool = False
    wrap_v: bool = False
    effect_scale: int = 0
    effect_psm: int = 2
    mip_af: int = 0
    alpha_test: bool = False
    atlas: bool = False
    explicit_lod: bool = False


SHEAR = ((6.25, 5.375), (0.25, -0.25))
MINIFY = ((4, 0), (0, 4))
CASES = (
    Case('mip_af1', MINIFY, mip_af=1, af=True),
    Case('mip_af8', MINIFY, mip_af=8, af=True),
    Case('mip_1to1', ((1, 0), (0, 1)), mip_af=8),
    Case('mip_magnified', ((0.25, 0), (0, 0.25)), mip_af=8),
    Case('mip_point', MINIFY, mip_af=8, point=True),
    Case('mip_alpha', MINIFY, mip_af=8, alpha_test=True),
    Case('mip_tex1', MINIFY, mip_af=8, explicit_lod=True),
    Case('mip_atlas', MINIFY, mip_af=8, atlas=True),
    Case('mip_painted', MINIFY, mip_af=8, hd=True, authored_point=True),
    Case('vram_periodic', ((8, 0), (0, 2)), af=True, wrap_v=True),
    Case('hd_periodic', ((8, 0), (0, 2)), hd=True, af=True, wrap_v=True),
    Case('vram_oblique_8', SHEAR, af=True),
    Case('vram_oblique_4', ((0.375, -0.25), (2, 3)), af=True, wrap_v=True),
    Case('hd_oblique_scaled_8', SHEAR, hd=True, af=True),
    Case('hd_perspective', ((4.375, 5.125), (0.5, -0.375)), hd=True, stq=True, af=True),
    Case('isotropic_minification', ((2, 0), (0, 2))),
    Case('magnification', ((0.5, 0), (0, 0.25)), hd=True),
    Case('vram_nearest', SHEAR, point=True),
    Case('hd_nearest', SHEAR, hd=True, point=True),
    Case('hd_authored_point', SHEAR, hd=True, authored_point=True),
    Case('ui_quad', SHEAR, hd=True, ui=True),
    Case('sprite_bilinear', ((7, 0), (0, 0.5)), hd=True, sprite=True),
    Case('clut_bilinear', SHEAR, clut=True),
    Case('snapshot_bilinear', SHEAR, feedback=True),
    Case('ct16_effect_scale2', ((1, 0), (0, 0.5)), wrap_v=True, effect_scale=2),
    Case('ct16_effect_scale3_mirrored', ((-0.5, 0), (0, 1)), effect_scale=3),
    Case('ct16s_effect_scale3', ((0.5, 0), (0, -1)), effect_scale=3, effect_psm=10),
    Case('ct16_effect_scale5_repeat_mirrored', ((-0.5, 0), (0, -1)), wrap_v=True, effect_scale=5),
    Case('ct16s_effect_scale5_clamp', ((0.5, 0), (0, 1)), effect_scale=5, effect_psm=10),
    Case('ct24_effect_scale2', ((1, 0), (0, -0.5)), effect_scale=2, effect_psm=1),
    Case('ct32_effect_scale2', ((-0.5, 0), (0, 1)), wrap_v=True, effect_scale=2, effect_psm=0),
)


def effect_color(x, y, sx, sy):
    return ((x*5 + sx*11 + sy*6) % 32, (y*3 + sy*7 + sx*2) % 32,
            (x*3+y*5+sx*7+sy*11) % 32, (x^y^sx^sy)&1)


def pack(case, pixels, marked):
    sx, sy = (2, 1) if case.hd else (1, 1)
    w, h = 8 // sx, 8 // sy
    q_grad = np.array([1 / 64, 1 / 128]) if case.stq else np.zeros(2)
    setup = np.zeros((2, 44), '<u4')
    # Setup index 1 exercises masking without relying on record zero.
    s = setup[1]
    s[0] = 2 | 8192 | (0 if case.stq else 16) | (0 if case.ui else 512) | (0 if case.point else 16384)
    s[7] = (1 << 20) | ((not case.wrap_v) << 26) | ((1 if case.ui else 2) << 8)  # decal, repeat u, GEQUAL
    s[14] = 0x13 if case.clut else 0
    s[15] = (w.bit_length() - 1) | ((h.bit_length() - 1) << 8)
    s[25] = 8 if case.feedback else 0
    if case.alpha_test:
        s[0] |= 64
        s[7] |= 5
        s[8] = 96
    if case.explicit_lod:
        # Fixed GS LOD 1, three lower levels, linear magnification and linear mip nearest.
        s[36] = 1 | (3 << 1) | (1 << 4) | (4 << 5) | (16 << 16)
    if case.atlas:
        s[25:28] = [32, 5 << 16, 5 << 16]
    if case.hd:
        s[36:44] = [0, 8, 8, 0, 0, w, h, 4 | (256 if case.authored_point else 0)]
    if case.feedback:
        s[30:32] = [64, 128]
    si = 1 | (0x80000000 if marked and not case.sprite else 0)
    source_side = 0
    source_image = b''
    packed_16 = case.effect_psm in (2, 10)
    if case.effect_scale:
        s[14], s[20] = case.effect_psm, 0xc040
        if marked:
            n = case.effect_scale
            source_side = 8 * n
            if packed_16:
                s[25] = 16 | 256  # immutable packed native-effect texture
                s[28:30] = np.asarray(np.diag(case.jacobian) * 0.5, '<f4').view('<u4')
            else:
                s[25] = 4096  # native rendered surface chart
                s[28:32] = [8, 8, 0, case.effect_psm]
            packed = np.zeros((source_side, source_side), '<u4')
            for y in range(8):
                for x in range(8):
                    for sub_y in range(n):
                        for sub_x in range(n):
                            r, g, b, a = effect_color(x, y, sub_x, sub_y)
                            stored = (r | (g << 5) | (b << 10) | (a << 15)) if packed_16 else (
                                r * 8 | (g * 8 << 8) | (b * 8 << 16) | ((64 + a * 128) << 24))
                            packed[y * n + sub_y, x * n + sub_x] = stored
            source_image = packed.tobytes()
    verts = bytearray()
    for x, y in ((0, 0), (16, 0), (0, 16), (16, 0), (16, 16), (0, 16)):
        position = [x - 0.5, y - 0.5] if case.effect_scale and not packed_16 else [x, y]
        p = np.array(case.jacobian) @ position + [0.875, 2.125]
        q = 1 + q_grad @ [x, y]
        st = p / [8, 8] if case.stq else p * 16 / [sx, sy]
        verts += struct.pack('<11fI', x, y, 0.5, 128, 128, 128, 128, *st, q, 0, si)
    payload = pixels.astype('u1').tobytes()
    world_geometry = bytes(4)
    view = struct.pack('<4f', SIDE, SIDE, SIDE, 0)
    return struct.pack('<3I', case.hd, source_side, case.mip_af) + source_image + verts + setup.tobytes() + world_geometry + view + payload


def effect_oracle(case):
    # Reference to GS sample_upscaled, independent of GPU swizzle/lanes.
    n = case.effect_scale
    def tap(ix, iy):
        x, sx = divmod(ix,n)
        y, sy = divmod(iy,n)
        r,g,b,a = effect_color(x%8,y%8 if case.wrap_v else min(7,max(0,y)),sx,sy)
        return np.array([r*8, g*8, b*8, 64 if case.effect_psm==1 else 64+a*128])
    output = np.empty((SIDE,SIDE,4),'u1')
    for y in range(SIDE):
        for x in range(SIDE):
            at = (np.array(case.jacobian) @ [x,y] + [0.875,2.125])*n - 0.5
            i,j = np.floor(at).astype(int)
            fx,fy = at-[i,j]
            c = (tap(i,j)*(1-fx) + tap(i+1,j)*fx)*(1-fy) + (tap(i,j+1)*(1-fx) + tap(i+1,j+1)*fx)*fy
            output[y,x] = np.floor(c+0.5)
    return output


def sample(pixels, p, tap_offset, wrap_v):
    # Continuous texture coordinates with origin at the corner of texel 0.
    t = p + tap_offset - 0.5
    u, v = np.floor(t).astype(int)
    fx, fy = t - [u, v]
    return sum(pixels[(v + j) % 8 if wrap_v else np.clip(v + j, 0, 7), (u + i) % 8] * wx * wy
               for j, wy in enumerate((1 - fy, fy)) for i, wx in enumerate((1 - fx, fx)))


def oracle(case, pixels):
    j = np.array(case.jacobian, dtype=float)
    q_grad = np.array([1 / 64, 1 / 128]) if case.stq else np.zeros(2)
    taps = set()
    result = np.empty((SIDE, SIDE, 4), 'u1')
    for y in range(SIDE):
        for x in range(SIDE):
            center = np.array([x + 0.5, y + 0.5])
            q = 1 + q_grad @ center
            p = (j @ center + [0.875, 2.125]) / q
            # Independent numerical SVD of the projected Jacobian.
            axes, (major, minor), _ = np.linalg.svd((j - np.outer(p, q_grad)) / q)
            span = min(major, 8)
            ratio = span / max(1, minor)
            n = int(np.ceil(span)) if ratio >= 1.5 else 1
            taps.add(n)
            offsets = (np.arange(n) + 0.5 - n / 2) * span / n
            rgba = np.mean([sample(pixels, p, axes[:, 0] * offset, case.wrap_v) for offset in offsets], axis=0)
            result[y, x] = np.floor(rgba + 0.5).astype('u1')
    return result, sorted(taps)


def build(fixture, obj, software, vulkan_library=None):
    engine = ROOT / 'upstream/runtime/core/engine/include'
    if software:
        if vulkan_library is None:
            from vulkan_fixture import library_path
            dll = library_path()
        else:
            dll = vulkan_library.resolve(strict=True)
        exe = obj / 'pc-scene-anisotropy'
        headers = ROOT / 'upstream/runtime/core/engine/vulkan/include'
        subprocess.run([os.getenv('CXX', 'g++'), '-std=c++20', '-O2', '-pthread', '-I' + str(headers), '-I' + str(engine),
                        str(fixture), str(dll), '-Wl,-rpath,' + str(dll.parent), '-o', str(exe)],
                       check=True, timeout=120)
        return exe, dll, os.environ.copy()

    dll = VULKAN / 'lib/at1_vulkan.dll'
    exe = obj / 'pc-scene-anisotropy.exe'
    env = windows_env(obj)
    subprocess.run([str(COMPILER), '-std=c++20', '-O2', '-static-libgcc', '-static-libstdc++',
                    '-I' + winpath(VULKAN / 'include'), '-I' + winpath(engine), winpath(fixture),
                    winpath(VULKAN / 'lib/libat1_vulkan.dll.a'), '-o', winpath(exe)],
                   env=env, check=True, timeout=120)
    return exe, dll, env


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--backend', choices=('vulkan', 'vulkan-cpu'), default='vulkan')
    p.add_argument('--vulkan-library', type=Path, help='project Vulkan renderer shared library (vulkan-cpu only)')
    args = p.parse_args()
    software = args.backend == 'vulkan-cpu'
    if (software and sys.platform != 'linux') or (args.vulkan_library and not software):
        p.error('vulkan-cpu and --vulkan-library require Linux')
    powershell = require_windows_fixture() if not software else None
    obj, out = Path(os.environ['AGENT_OBJ_DIR']), Path(os.environ['AGENT_OUT_DIR'])
    fixture = Path(__file__).with_name('pc_scene_anisotropy_vulkan.cpp')
    exe, dll, env = build(fixture, obj, software, args.vulkan_library)
    y, x = np.mgrid[:8, :8]
    pixels = np.stack((16 + (x % 2) * 224, 16 + (y % 2) * 224,
                       ((x * 91) ^ (y * 67)) & 255, 64 + x * 3 + y * 5), axis=-1).astype(float)
    striped = pixels.copy()
    striped[..., 1] = 16 + (y // 4) * 224  # authored bands orthogonal to the alias
    def art(case):
        if case.mip_af and case.jacobian == MINIFY:
            return np.full((8, 8, 4), (255, 0, 0, 128), dtype='u1')
        return striped if case.name.endswith('_periodic') else pixels

    y, x = np.mgrid[:SIDE, :SIDE]
    feedback = np.stack((x * 11, y * 13, (x ^ y) * 17, 64 + x * 2 + y * 4), axis=-1).astype('u1')
    paths = {}
    for marked in (False, True):
        path = obj / f'input-{int(marked)}.bin'
        path.write_bytes(feedback.tobytes() + struct.pack('<I', len(CASES)) +
                         b''.join(pack(case, art(case), marked) for case in CASES))
        paths[marked] = path

    def run(label, marked):
        rgba = obj / f'{label}.rgba'
        def quote(s):
            return "'" + s.replace("'", "''") + "'"
        paths_in = (exe, paths[marked], rgba)
        argv = [*map(str, paths_in), args.backend]
        if not software:
            args_win = [*map(winpath, paths_in), args.backend]
            script = ("$ErrorActionPreference='Stop'; $env:PATH=" + quote(winpath(dll.parent)) +
                      "+';'+$env:PATH; & " + ' '.join(map(quote, args_win)) + '; exit $LASTEXITCODE')
            argv = [powershell, '-NoProfile', '-NonInteractive', '-Command', script]
        proc = subprocess.run(argv, env=env, capture_output=True, text=True, timeout=90)
        print(proc.stdout + proc.stderr, flush=True)
        assert proc.returncode == 0 and f'PASS PC scene shader cases={len(CASES)}' in proc.stdout
        return np.fromfile(rgba, 'u1').reshape(len(CASES), SIDE, SIDE, 4)

    plain = run('unmarked', False)
    actual = run('marked', True)
    shader_sources = {str(path.relative_to(ROOT)): sha(path) for path in sorted((ROOT / SHADERS).rglob('*')) if path.is_file()}
    report = {'backend': args.backend, 'shader_sha256': shader_sources, 'vulkan_sha256': sha(dll), 'cases': []}
    for case, result, old in zip(CASES, actual, plain):
        assert np.any(old[..., 3]), (case.name, 'must cover actual pixels')
        changed = int(np.count_nonzero(np.any(result != old, axis=-1)))
        row = {'case': case.name, 'changed_pixels': changed}
        if case.mip_af and case.jacobian != MINIFY:
            # At 1:1 and under magnification an AF marker must not soften
            # the alternating level-zero texels or change their alpha.
            assert np.ptp(old[..., 0]) > 0 and changed == 0, (case.name, changed)
        elif case.mip_af:
            # A 4:1 isotropic footprint reads level two only on eligible draws.
            # The authored TEX1 choice wins even on the marked shape.
            levels = ([255, 0, 0, 128], [0, 255, 0, 128], [0, 0, 255, 128])
            native = int(case.explicit_lod)
            expected = 2 if case.af else native
            assert np.all(old == levels[native]), case.name
            assert np.all(result == levels[expected]), (case.name, result[0, 0])
            row.update(requested_af=case.mip_af, expected_level=expected)
        elif case.effect_scale:
            expected = effect_oracle(case)
            errors = np.abs(result.astype(int) - expected)
            err = int(errors.max())
            y, x, _ = np.unravel_index(errors.argmax(), errors.shape)
            assert changed >= SIDE * SIDE // 2 and err <= 1, (
                case.name, changed, err, (x, y), result[y, x].tolist(), expected[y, x].tolist())
            row.update(source_scale=case.effect_scale, max_rgba_error=err)
        elif case.af:
            expected, taps = oracle(case, art(case))
            err = np.max(np.abs(result.astype(int) - expected))
            if case.name.endswith('_periodic'):
                assert np.all(result[..., 0] == 128), (case.name, 'false striped color', np.unique(result[..., 0]))
                assert np.ptp(result[..., 1]) == 224 and np.array_equal(result[..., 1], old[..., 1]), case.name
                row['retained_band_contrast'] = int(np.ptp(result[..., 1]))
            assert changed >= SIDE * SIDE // 2 and err <= 1, (case.name, changed, err)
            row.update(oracle_taps=taps, max_rgba_error=int(err))
        else:
            assert changed == 0, case.name
        report['cases'].append(row)
    (out / f'pc-scene-anisotropy-{args.backend}.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
