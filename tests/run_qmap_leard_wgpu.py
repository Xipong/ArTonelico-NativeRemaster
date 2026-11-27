#!/usr/bin/env python3
"""Replay the captured Leard Qmap seam through the production 3x GS raster."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import zipfile

import numpy as np
from PIL import Image

from run_pc_scene_wgpu import G, R, ROOT, REGS, painter_sources

sys.path.insert(0, str(ROOT/'tools'))
from artonelico_resources import decompress_lzr, read_elf_index, read_fp_index  # pyright: ignore[reportMissingImports]
from edit_indexed_tim2 import layout  # pyright: ignore[reportMissingImports]
from resource_profile import load_profile, validate_elf  # pyright: ignore[reportMissingImports]

FRAME = 14824
SCALE = 3
ROIS = ((128, 95, 92, 80), (380, 205, 64, 76))
WORDS = sum(w*h*SCALE**2 for _, _, w, h in ROIS)
CAPTURE_EXE = '7ea9827f298588b6d20746a45eac34d5832d3533b7b6271e94bbb6a177e0e0f6'
CAPTURE_SHA = {
    'public-probe.zip': 'cbd89a746e2e9bb10a7551a838a41f77c9196decc3a7a397fc63565a30a1d239',
    'gs-private.zip': '9293121ae5e1b13a8f02b67072beb6999653128c7bae947558970d261d8fcd95',
}
COMPRESSED_SHA = 'df6e26e2a3eb3cf6023fa4873fc2fc769d17cc856b48e7b1dd68e6358b642631'
TIM2_SHA = 'f83b0929676ecb4552b8b1cc684ff231429094153bad446c20b05aad6ddf3250'
OWNED_ID, NEIGHBOUR_ID = 0x4f4ffc, 0x4f4fe8


def check(ok, problem):
    if not ok:
        raise ValueError(problem)


def source_atlas(elf_path, rpk):
    elf = elf_path.read_bytes()
    image = validate_elf(elf, load_profile())
    handle, _, name = struct.unpack('<III', image.read(0x4f4cc8, 12))
    material = b'res/Qmap/Q38/Q38_012.tm2'
    check(handle == 2025 and image.read(name, len(material)+1) == material+b'\x00', 'wrong texture registry')
    table, index, kind = struct.unpack('<I4xh2xI', image.read(0x4f56e0, 16))
    check(kind == 50 and index >= 0 and table+index*20 == OWNED_ID, 'wrong type-50 Qmap descriptor')
    cells = []
    for addr in (OWNED_ID, NEIGHBOUR_ID):
        tex, l, t, r, b, w, h, *_ = struct.unpack('<10H', image.read(addr, 20))
        check(tex == handle and (r-l+1, b-t+1) == (w, h), 'invalid retail Qmap cell')
        cells.append((l,t,r,b))
    check(cells == [(96,0,136,63), (64,0,95,63)], 'unexpected atlas neighbour')
    pack = next(e for e in read_elf_index(elf, rpk.stat().st_size) if e.name == 'fpack/qmap_Q38.fp')
    member = read_fp_index(elf, 0x309ac0, 20, pack.size)[17]
    check(member.name == material.decode()+'.lzr', 'wrong packed member ordinal')
    with rpk.open('rb') as f:
        f.seek(pack.offset+member.offset)
        compressed = f.read(member.size)
    check(sha256(compressed).hexdigest() == COMPRESSED_SHA, 'Qmap LZR member drift')
    tim2 = decompress_lzr(compressed)
    check(sha256(tim2).hexdigest() == TIM2_SHA, 'Qmap TIM2 payload drift')
    _, indices, _, _ = layout(tim2)
    check(len(indices) == 256**2, 'expected 256x256 PSMT8 indices')
    physical = np.frombuffer(tim2, '<u4', count=256, offset=64+len(indices))
    # TIM2's CSM1 palette is not in logical index order. Keep its raw GS alpha.
    i = np.arange(256)
    palette = physical[(i&~24) | ((i&8)<<1) | ((i&16)>>1)]
    pixels = palette[np.frombuffer(indices, 'u1').reshape(256,256)]
    check(np.all(pixels[33:37, 95] >> 24) and not np.any(pixels[33:37, 96] >> 24),
          'adjacent column no longer predicts the seam')
    return cells, indices, palette


def captured_draws(directory, indices, palette):
    for name, expected in CAPTURE_SHA.items():
        check(sha256((directory/name).read_bytes()).hexdigest() == expected, f'unexpected capture archive {name}')
    with zipfile.ZipFile(directory/'public-probe.zip') as z:
        check(json.loads(z.read('public-probe.json'))['runner_sha256'] == CAPTURE_EXE, 'capture EXE drift')
        records = [json.loads(line.split(b'[gs-raw] ',1)[1]) for line in z.read('native.log').splitlines()
                   if b'[gs-raw] ' in line]
    wanted = (26,27,39)
    rows = {r['primitive']:r for r in records if r['render_frame'] == FRAME and r['primitive'] in wanted}
    check(set(rows) == set(wanted) and all(r['admitted_by_draw_filter'] and len(r['vertices']) == 3
          for r in rows.values()), 'missing admitted Qmap triangle records')
    with zipfile.ZipFile(directory/'gs-private.zip') as z:
        def read(n, stage):
            raw = z.read(f'qa-{FRAME}-{n}-{stage}.bin')
            expected = (SCALE,256,256,512) if stage == 'before' else (SCALE,0,0,512)
            s, w, h, count = struct.unpack_from('<4I', raw)
            check((s,w,h,count) == expected, 'unexpected capture layout')
            index_base = 16+count*4
            if stage == 'before':
                check(raw[16:16+palette.nbytes] == palette.tobytes() and
                      raw[index_base:index_base+w*h] == indices, 'capture index or latched CLUT differs from retail')
            words = np.frombuffer(raw, '<u4', offset=index_base+w*h)
            check(words.size == WORDS, 'invalid captured destination size')
            return words
        before, first, second = read(26,'before'), read(26,'after'), read(27,'after')
        check(np.array_equal(first, read(27,'before')), 'draws 26 and 27 not consecutive on captured destination')
    return [rows[n] for n in wanted], before, first, second


def run_gpu(obj, draws, seed):
    sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT',
        ROOT.parents[1]/'toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
    lib = (sdk/'lib/libwgpu_native.so').resolve(strict=True)
    cxx = os.environ.get('CXX', 'g++')
    flags = ['-std=c++20','-O0','-ffp-contract=off','-DPS2_GPU','-ffunction-sections','-fdata-sections','-pthread',
             *['-I'+str(p) for p in (obj,G,R/'src',R/'include',R.parent/'engine/include',ROOT/'native',sdk/'include')]]
    fixture = ROOT/'tests/qmap_leard_wgpu.cpp'
    bound_sources = [G/'gpu.cpp', G/'gs.wgsl', G/'sprite_texture_bounds.hpp', fixture]

    def hashes():
        return {str(p.relative_to(ROOT)):sha256(p.read_bytes()).hexdigest() for p in bound_sources}

    source_sha = hashes()
    sources = [fixture, *painter_sources(obj)[1:]]

    def compile_one(src):
        target = obj/(src.stem+'.o')
        subprocess.run([cxx,*flags,'-c',src,'-o',target], check=True, timeout=180)
        return target

    with ThreadPoolExecutor(max_workers=3) as pool:
        objects = list(pool.map(compile_one, sources))
    exe = obj/'qmap-leard'
    subprocess.run([cxx,*objects,'-Wl,--gc-sections','-pthread',lib,'-Wl,-rpath,'+str(lib.parent),'-o',exe],
                   check=True, timeout=120)
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj/'cache'), PS2_GPU_BACKEND='vulkan',
               PS2_GPU_FALLBACK='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', PS2_SCALE=str(SCALE))
    result = obj/'result.bin'
    proc = subprocess.run([exe,seed,draws,result], env=env, capture_output=True, text=True, timeout=120)
    if proc.returncode or 'Validation Error' in proc.stderr:
        raise RuntimeError(f'offscreen Qmap replay exited {proc.returncode}\n{proc.stdout}{proc.stderr}')
    check(hashes() == source_sha, 'consumer or shader changed during replay')
    return np.fromfile(result, '<u4').reshape(9, WORDS), source_sha


def rgb(words):
    return np.stack([words >> shift & 255 for shift in (0,8,16)], axis=-1).astype('i2')


def render_check(observed, before, first, second, record, cell, source_sha, out):
    old, fixed, old_pair, fixed_pair, point, point_owned, wrong_cell, other, other_owned = observed
    errors = [int(np.abs(rgb(a)-rgb(b)).max()) for a,b in ((old,first),(old_pair,second))]
    check(max(errors) <= 1, f'unclamped control does not reproduce the authentic pre/post pixels: {errors}')
    check(all(np.array_equal(a,b) for a,b in ((point,point_owned),(old,wrong_cell),(other,other_owned))),
          'point, mismatched cell, or another material in the same atlas changed')
    x0,y0,w0,h0 = ROIS[1]
    skip = WORDS-w0*h0*SCALE**2

    def crop(words):
        return words[skip:].reshape(h0,w0,SCALE,SCALE).transpose(0,2,1,3).reshape(h0*SCALE,w0*SCALE)

    y,x = np.mgrid[:h0*SCALE,:w0*SCALE]
    x,y = x0+x/SCALE,y0+y/SCALE
    v0,v1,*_ = record['vertices']
    left = (v0['xyz'][0] - (record['xyoffset'] & 65535))/16
    u = v0['uv'][0]/16+(x-left)*(v1['uv'][0]-v0['uv'][0])/(v1['xyz'][0]-v0['xyz'][0])
    fringe = (u < cell[0]+0.5) | (u > cell[2]+0.5)
    rgbmask = 0xffffff
    delta, delta_pair = crop(old)^crop(fixed), crop(old_pair)^crop(fixed_pair)
    check(not np.any(delta[~fringe]) and not np.any(delta_pair[~fringe]) and
          np.array_equal(old[:skip],fixed[:skip]) and np.array_equal(old_pair[:skip],fixed_pair[:skip]),
          'ownership affected a sample outside the captured U fringe')
    stripe = (y >= 252) & (y < 259) & (x >= 418.625) & (x < 419.4)

    def leaks(pixels):
        return int(np.count_nonzero((crop(pixels)[stripe]^crop(before)[stripe])&rgbmask))

    stripe_before, stripe_after = leaks(old), leaks(fixed)
    check((stripe_before,stripe_after,leaks(old_pair),leaks(fixed_pair)) == (41,0,41,0),
          'expected all 41 contaminated U-fringe samples to return to captured background')
    report = {'frame':FRAME, 'primitives':[26,27], 'capture_exe_sha256':CAPTURE_EXE, 'gs_scale':SCALE,
              'capture_samples_per_case':WORDS, 'max_capture_error_rgb_lsb':errors, 'cell_va':hex(OWNED_ID),
              'cell':cell, 'neighbour_va':hex(NEIGHBOUR_ID), 'tim2_sha256':TIM2_SHA,
              'stripe_before':stripe_before, 'stripe_after':stripe_after,
              'all_rgb_changes':int(np.count_nonzero(delta&rgbmask)),
              'pair_rgb_changes':int(np.count_nonzero(delta_pair&rgbmask)), 'consumer_sha256':source_sha,
              'refusal_controls':['point','wrong cell','same-atlas other material']}
    for name, pixels in (('captured',first), ('unclamped',old), ('fixed',fixed), ('background',before)):
        Image.fromarray(rgb(crop(pixels))[125:178,104:136].astype('u1')).save(out/f'{name}-leard.png')
    (out/'qmap-leard.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report, indent=2), flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--elf', type=Path, required=True, help='Japanese retail SLPS_256.04')
    ap.add_argument('--rpk', type=Path, required=True, help='same retail RPK.BIN')
    ap.add_argument('--capture', type=Path, required=True, help='directory containing the two bound QA archives')
    args = ap.parse_args()
    obj, out = (Path(os.environ[k]) for k in ('AGENT_OBJ_DIR','AGENT_OUT_DIR'))
    cells, indices, palette = source_atlas(args.elf,args.rpk)
    rows, before, first, second = captured_draws(args.capture,indices,palette)
    draws, seed = obj/'draws.txt', obj/'seed.bin'

    def words(r):
        return [*(r[k] for k in REGS), *(x for v in r['vertices'] for k in ('xyz','uv','rgba','stq_bits','fog')
                                         for x in (v[k] if k != 'fog' else (v[k],)))]

    draws.write_text(''.join(' '.join(map(str, row))+'\n' for row in (*cells, *(words(r) for r in rows))))
    seed.write_bytes(indices+palette.tobytes()+before.tobytes())
    observed, source_sha = run_gpu(obj,draws,seed)
    render_check(observed,before,first,second,rows[0],cells[0],source_sha,out)


if __name__ == '__main__':
    main()
