#!/usr/bin/env python3
"""Pinned Windows wgpu-native, full production scene WGSL, no game or assets.

Run under agent-storage with agent-python, e.g. --backend vulkan --baseline ded7f4f.
"""
import argparse
from dataclasses import dataclass
import json
import os
from pathlib import Path
import struct
import subprocess

import numpy as np

from gs_date24_native import COMPILER, POWERSHELL, WGPU, sha, winpath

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


SHEAR = ((6.25, 5.375), (0.25, -0.25))
CASES = (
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
)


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
    view = struct.pack('<4f', SIDE, SIDE, SIDE, 1)
    return struct.pack('<I', case.hd) + verts + setup.tobytes() + arena + view + vram + tables + clut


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
            n = int(np.ceil(ratio)) if ratio >= 1.5 else 1
            taps.add(n)
            offsets = (np.arange(n) + 0.5 - n / 2) * span / n
            rgba = np.mean([sample(pixels, p, axes[:, 0] * offset, case.wrap_v) for offset in offsets], axis=0)
            result[y, x] = np.floor(rgba + 0.5).astype('u1')
    return result, sorted(taps)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--backend', choices=('vulkan', 'dx12'), default='vulkan')
    p.add_argument('--baseline', help='compare unmarked output to the exact shader from this Git revision')
    args = p.parse_args()
    obj, out = Path(os.environ['AGENT_OBJ_DIR']), Path(os.environ['AGENT_OUT_DIR'])
    fixture = Path(__file__).with_name('pc_scene_anisotropy_wgpu.cpp')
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
    y, x = np.mgrid[:8, :8]
    pixels = np.stack((16 + (x % 2) * 224, 16 + (y % 2) * 224,
                       ((x * 91) ^ (y * 67)) & 255, 64 + x * 3 + y * 5), axis=-1).astype(float)
    y, x = np.mgrid[:SIDE, :SIDE]
    feedback = np.stack((x * 11, y * 13, (x ^ y) * 17, 64 + x * 2 + y * 4), axis=-1).astype('u1')
    paths = {}
    for marked in (False, True):
        path = obj / f'input-{int(marked)}.bin'
        path.write_bytes(feedback.tobytes() + struct.pack('<I', len(CASES)) +
                         b''.join(pack(case, pixels, marked) for case in CASES))
        paths[marked] = path

    def run(label, shader, marked):
        rgba = obj / f'{label}.rgba'
        def quote(s):
            return "'" + s.replace("'", "''") + "'"
        argv = [winpath(path) for path in (exe, shader, paths[marked], rgba)] + [args.backend]
        script = ("$ErrorActionPreference='Stop'; $env:PATH=" + quote(winpath(dll.parent)) +
                  "+';'+$env:PATH; & " + ' '.join(map(quote, argv)) + '; exit $LASTEXITCODE')
        proc = subprocess.run([POWERSHELL, '-NoProfile', '-NonInteractive', '-Command', script],
                              env=env, capture_output=True, text=True, timeout=90)
        print(proc.stdout + proc.stderr, flush=True)
        assert proc.returncode == 0 and f'PASS PC scene shader cases={len(CASES)}' in proc.stdout
        return np.fromfile(rgba, 'u1').reshape(len(CASES), SIDE, SIDE, 4)

    shader = ROOT / SHADER
    plain = run('unmarked', shader, False)
    actual = run('marked', shader, True)
    report = {'backend': args.backend, 'shader_sha256': sha(shader), 'wgpu_sha256': sha(dll), 'cases': []}
    if args.baseline:
        baseline = obj / 'baseline.wgsl'
        baseline.write_bytes(subprocess.check_output(['git', 'show', f'{args.baseline}:{SHADER.as_posix()}'], cwd=ROOT))
        assert np.array_equal(plain, run('baseline', baseline, False)), 'unmarked path changed from baseline'
        report['baseline_sha256'] = sha(baseline)
    for case, result, old in zip(CASES, actual, plain):
        assert np.any(old[..., 3]), (case.name, 'must cover actual pixels')
        changed = int(np.count_nonzero(np.any(result != old, axis=-1)))
        row = {'case': case.name, 'changed_pixels': changed}
        if case.af:
            expected, taps = oracle(case, pixels)
            err = np.max(np.abs(result.astype(int) - expected))
            assert changed >= SIDE * SIDE // 2 and err <= 1, (case.name, changed, err)
            row.update(oracle_taps=taps, max_rgba_error=int(err))
        else:
            assert changed == 0, case.name
        report['cases'].append(row)
    (out / f'pc-scene-anisotropy-{args.backend}.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
