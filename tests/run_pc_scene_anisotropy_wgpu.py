#!/usr/bin/env python3
"""Pinned wgpu-native, full production scene WGSL, no game or assets.

Run under agent-storage with agent-python, e.g. --backend vulkan --baseline ded7f4f.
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

from wgpu_test_support import COMPILER, POWERSHELL, WGPU, sha, winpath

ROOT = Path(__file__).resolve().parents[1]
SHADER = Path('upstream/runtime/runtime/src/gs/gpu/hwdraw.wgsl')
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


SHEAR = ((6.25, 5.375), (0.25, -0.25))
CASES = (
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
    setup = np.zeros(96, '<u4')
    # Setup index 1 exercises masking without relying on record zero.
    s = setup[48:]
    s[0] = 2 | 8192 | (0 if case.stq else 16) | (0 if case.ui else 512) | (0 if case.point else 16384)
    s[7] = (1 << 20) | ((not case.wrap_v) << 26) | ((1 if case.ui else 2) << 8)  # decal, repeat u, GEQUAL
    s[14] = 0x13 if case.clut else 0
    s[15] = (w.bit_length() - 1) | ((h.bit_length() - 1) << 8)
    s[25:30] = [0, 1, 0, 0x33, 0xffffffff]  # linear test-only address table for raw_axes
    s[41] = 8 if case.feedback else 0
    s[42] = 64
    if case.feedback:
        s[46:48] = [64, 128]
    si = 1 | (0x80000000 if marked and not case.sprite else 0)
    verts = bytearray()
    for x, y in ((0, 0), (16, 0), (0, 16), (16, 0), (16, 16), (0, 16)):
        p = np.array(case.jacobian) @ [x, y] + [0.875, 2.125]
        q = 1 + q_grad @ [x, y]
        st = p / [8, 8] if case.stq else p * 16 / [sx, sy]
        verts += struct.pack('<11fI', x, y, 0.5, 128, 128, 128, 128, *st, q, 0, si)
    payload = pixels.astype('u1').tobytes()
    arena = payload + struct.pack('<8I', 0, 8, 8, 0, 0, w, h, 4 | (256 if case.authored_point else 0))
    clut = payload + bytes((512 - 64) * 4)
    vram = np.arange(64, dtype='<u4').tobytes() if case.clut else payload
    tables = (np.arange(64, dtype='<u4') * 4).tobytes()
    n = case.effect_scale or 1
    if case.effect_scale:
        s[14], s[20] = case.effect_psm, 0xc040
        halfword = case.effect_psm in (2, 10)
        s[25:30] = [0, 1, 0, 0x233, 0xffff] if halfword else [0, 1, 0, 0x33, 0xffffffff]
        if marked:
            s[41] = 16
            s[44:46] = np.asarray(np.diag(case.jacobian) * 0.5, '<f4').view('<u4')
        packed = np.zeros((32 if halfword else 64)*n*n, '<u4')
        for y in range(8):
            for x in range(8):
                for sy in range(n):
                    for sx in range(n):
                        r,g,b,a = effect_color(x,y,sx,sy)
                        if halfword:
                            at = ((y*8+x)//2)*n*n + sy*n+sx
                            packed[at] |= (r | (g<<5) | (b<<10) | (a<<15)) << ((x&1)*16)
                        else:
                            packed[(y*8+x)*n*n+sy*n+sx] = r*8 | (g*8<<8) | (b*8<<16) | ((64+a*128)<<24)
        vram = packed.tobytes()
        tables = (np.arange(64, dtype='<u4') * (2 if halfword else 4)).tobytes()
    view = struct.pack('<4f', SIDE, SIDE, SIDE, n*n)
    return struct.pack('<I', case.hd) + verts + setup.tobytes() + arena + view + vram.ljust(64*25*4,b'\0') + tables + clut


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


def build(fixture, obj, software, wgpu_library=None):
    if software:
        if wgpu_library is None:
            import wgpu
            from wgpu.backends.wgpu_native._ffi import lib_version_info
            pin = json.loads((ROOT / 'tests/vendor/wgpu-native/manifest.json').read_text())['wgpu_native']['tag']
            assert 'v' + '.'.join(map(str, lib_version_info)) == pin, lib_version_info
            assert wgpu.__file__ is not None
            dll = Path(wgpu.__file__).parent / 'resources/libwgpu_native-release.so'
        else:
            dll = wgpu_library.resolve(strict=True)
        exe = obj / 'pc-scene-anisotropy'
        headers = ROOT / 'tests/vendor/wgpu-native/include'
        subprocess.run([os.getenv('CXX', 'g++'), '-std=c++20', '-O2', '-pthread', '-I' + str(headers),
                        str(fixture), str(dll), '-Wl,-rpath,' + str(dll.parent), '-o', str(exe)],
                       check=True, timeout=120)
        return exe, dll, os.environ.copy()

    dll = WGPU / 'lib/wgpu_native.dll'
    exe = obj / 'pc-scene-anisotropy.exe'
    env = os.environ.copy()
    env.update(TEMP=winpath(obj), TMP=winpath(obj))
    env['WSLENV'] = ':'.join([k for k in env.get('WSLENV', '').split(':')
                              if k and k.split('/')[0] not in {'TEMP', 'TMP'}] + ['TEMP', 'TMP'])
    subprocess.run([str(COMPILER), '-std=c++20', '-O2', '-static-libgcc', '-static-libstdc++',
                    '-I' + winpath(WGPU / 'include'), winpath(fixture),
                    winpath(WGPU / 'lib/libwgpu_native.dll.a'), '-o', winpath(exe)],
                   env=env, check=True, timeout=120)
    return exe, dll, env


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--backend', choices=('vulkan', 'dx12', 'vulkan-cpu'), default='vulkan')
    p.add_argument('--wgpu-library', type=Path, help='pinned Linux wgpu-native shared library (vulkan-cpu only)')
    reference = p.add_mutually_exclusive_group()
    reference.add_argument('--baseline', help='compare marked and unmarked output to this Git revision')
    reference.add_argument('--reference-shader', type=Path, help='require exact output with this compatible WGSL source')
    args = p.parse_args()
    software = args.backend == 'vulkan-cpu'
    if (software and sys.platform != 'linux') or (args.wgpu_library and not software):
        p.error('vulkan-cpu and --wgpu-library require Linux')
    obj, out = Path(os.environ['AGENT_OBJ_DIR']), Path(os.environ['AGENT_OUT_DIR'])
    fixture = Path(__file__).with_name('pc_scene_anisotropy_wgpu.cpp')
    exe, dll, env = build(fixture, obj, software, args.wgpu_library)
    y, x = np.mgrid[:8, :8]
    pixels = np.stack((16 + (x % 2) * 224, 16 + (y % 2) * 224,
                       ((x * 91) ^ (y * 67)) & 255, 64 + x * 3 + y * 5), axis=-1).astype(float)
    striped = pixels.copy()
    striped[..., 1] = 16 + (y // 4) * 224  # authored bands orthogonal to the alias
    def art(case):
        return striped if case.name.endswith('_periodic') else pixels

    y, x = np.mgrid[:SIDE, :SIDE]
    feedback = np.stack((x * 11, y * 13, (x ^ y) * 17, 64 + x * 2 + y * 4), axis=-1).astype('u1')
    paths = {}
    for marked in (False, True):
        path = obj / f'input-{int(marked)}.bin'
        path.write_bytes(feedback.tobytes() + struct.pack('<I', len(CASES)) +
                         b''.join(pack(case, art(case), marked) for case in CASES))
        paths[marked] = path

    def run(label, shader, marked):
        rgba = obj / f'{label}.rgba'
        def quote(s):
            return "'" + s.replace("'", "''") + "'"
        paths_in = (exe, shader, paths[marked], rgba)
        argv = [*map(str, paths_in), args.backend]
        if not software:
            args_win = [*map(winpath, paths_in), args.backend]
            script = ("$ErrorActionPreference='Stop'; $env:PATH=" + quote(winpath(dll.parent)) +
                      "+';'+$env:PATH; & " + ' '.join(map(quote, args_win)) + '; exit $LASTEXITCODE')
            argv = [POWERSHELL, '-NoProfile', '-NonInteractive', '-Command', script]
        proc = subprocess.run(argv, env=env, capture_output=True, text=True, timeout=90)
        print(proc.stdout + proc.stderr, flush=True)
        assert proc.returncode == 0 and f'PASS PC scene shader cases={len(CASES)}' in proc.stdout
        return np.fromfile(rgba, 'u1').reshape(len(CASES), SIDE, SIDE, 4)

    shader = ROOT / SHADER
    plain = run('unmarked', shader, False)
    actual = run('marked', shader, True)
    report = {'backend': args.backend, 'shader_sha256': sha(shader), 'wgpu_sha256': sha(dll), 'cases': []}
    marked_baseline = [None] * len(CASES)
    if args.baseline:
        baseline = obj / 'baseline.wgsl'
        baseline.write_bytes(subprocess.check_output(['git', 'show', f'{args.baseline}:{SHADER.as_posix()}'], cwd=ROOT))
        assert np.array_equal(plain, run('baseline', baseline, False)), 'unmarked path changed from baseline'
        marked_baseline = run('baseline-marked', baseline, True)
        report['baseline_sha256'] = sha(baseline)
    if args.reference_shader:
        assert np.array_equal(plain, run('reference', args.reference_shader, False)), 'unmarked output changed'
        assert np.array_equal(actual, run('reference-marked', args.reference_shader, True)), 'marked output changed'
        report['reference_shader_sha256'] = sha(args.reference_shader)
    for case, result, old, before in zip(CASES, actual, plain, marked_baseline):
        assert np.any(old[..., 3]), (case.name, 'must cover actual pixels')
        changed = int(np.count_nonzero(np.any(result != old, axis=-1)))
        row = {'case': case.name, 'changed_pixels': changed}
        if case.effect_scale:
            err = int(np.max(np.abs(result.astype(int) - effect_oracle(case))))
            assert changed >= SIDE * SIDE // 2 and err <= 1, (case.name, changed, err)
            row.update(source_scale=case.effect_scale, max_rgba_error=err)
        elif case.af:
            expected, taps = oracle(case, art(case))
            err = np.max(np.abs(result.astype(int) - expected))
            if case.name.endswith('_periodic'):
                assert np.all(result[..., 0] == 128), (case.name, 'false striped color', np.unique(result[..., 0]))
                assert np.ptp(result[..., 1]) == 224 and np.array_equal(result[..., 1], old[..., 1]), case.name
                if before is not None:
                    assert np.array_equal(result[..., 1], before[..., 1]), (case.name, 'orthogonal band changed')
                    row['baseline_periodic_bias'] = int(np.max(np.abs(before[..., 0].astype(int) - 128)))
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
