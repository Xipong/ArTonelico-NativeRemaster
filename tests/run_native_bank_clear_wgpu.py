#!/usr/bin/env python3
"""Check native page fills, cross-bank scene copies and ordered readers on Linux Vulkan.

Run under agent-storage. Optional --archive binds, counts and replays the
original CT16 zero-clear draw records without opening the game or window.
"""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import tarfile

from run_pc_scene_wgpu import G, R, ROOT, painter_sources

NATURAL_SHA = '9eaef19023fb12a78b4fba28e55acedbe07cb269e5b4442318a437077a4569ec'
RECORD = struct.Struct('<9I17Q120s')
VERTEX = struct.Struct('<IIIBBBBfffIIB3x')


def retained_clears(archive, dest):
    with tarfile.open(archive) as cap:
        member = cap.getmember('./natural.bin')
        stream = cap.extractfile(member)
        if member.size != 11489316 or stream is None:
            raise ValueError('invalid natural draw stream')
        with stream:
            raw = stream.read()
    if hashlib.sha256(raw).hexdigest() != NATURAL_SHA:
        raise ValueError('unrecognized natural draw stream')
    contexts = Counter()
    clears = bytearray()
    complete, trailing = divmod(len(raw), RECORD.size)
    for i, r in enumerate(RECORD.iter_unpack(raw[:complete*RECORD.size])):
        # Exact authored CT16 class, observed in the retail effect stream.
        # The recorder stores effective PRIM, active GS context and vertices;
        # it does not capture global SCANMSK or each resulting batch decision.
        if (r[5], r[6], r[8], r[9], r[10], r[11], r[12]) != (2, 0, 3, 0x6000000000008001, 0xeeeeee, 6, 6):
            continue
        if (r[17], r[20], r[22], r[23], r[24], r[25]) != (
                0x780000007800, 0x00ff000000ff0000, 0x30000, 0, 0x020401ba, 0x100000010):
            continue
        a, b = (VERTEX.unpack_from(r[-1], j*VERTEX.size) for j in range(2))
        if a[:7] != (0x7800, 0x7800, 0, 0, 0, 0, 0) or b[:7] != (0x8800, 0x8800, 0, 0, 0, 0, 0):
            continue
        contexts[r[0]] += 1
        at = i*RECORD.size
        clears.extend(raw[at+68:at+172])  # 13 qwords of Context
        clears.extend(r[-1][:2*VERTEX.size])
    if contexts != Counter({27330: 1, **{f: 2 for f in range(27331, 27344)}}):
        raise ValueError(f'unexpected CT16 clear roster: {contexts}')
    dest.write_bytes(clears)
    print(f'{complete} complete retail draw records; {trailing} trailing bytes omitted; '
          f'{contexts.total()} exact CT16 clears across {len(contexts)} vblanks', flush=True)
    return dest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive', type=Path)
    args = parser.parse_args()
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    fixture = [retained_clears(args.archive, obj/'clears.bin')] if args.archive else []
    sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT', '/home/xipong/agent-work-main/toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
    lib = (sdk/'lib/libwgpu_native.so').resolve(strict=True)
    engine = R.parent/'engine'
    # The no-window fixture still needs the real dense effect writer. Use
    # the ordinary pipeline compiler and only change which jobs it runs in
    # this private translation unit; unrelated headless legs stay unchanged.
    gpu_source = (G/'gpu.cpp').read_text()
    startup = 'if (vulkan && window_scene) jobs[job_count++] = native_entry;'
    assert gpu_source.count(startup) == 1
    (obj/'gpu.cpp').write_text(gpu_source.replace(startup,
        'if (vulkan && (window_scene || std::getenv("AT1_TEST_DENSE_FEEDBACK"))) jobs[job_count++] = native_entry;'))
    sources = [ROOT/'tests/native_bank_clear_wgpu.cpp', *painter_sources(obj)[1:], G/'authored_painter.cpp',
               *(engine/name for name in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp', 'wgpu_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-O1', '-ffp-contract=off', '-DPS2_GPU', '-ffunction-sections', '-fdata-sections', '-pthread',
             *['-I'+str(p) for p in (obj, G, R/'src', R/'include', R.parent/'engine/include', ROOT/'native', sdk/'include')]]

    def compile_one(src):
        target = obj/(src.stem+'.o')
        subprocess.run([cxx,*flags,'-c',src,'-o',target],check=True,timeout=180)
        return target

    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj/'native-bank-clear'
    subprocess.run([cxx,*objects,'-Wl,--gc-sections','-pthread',str(lib),'-Wl,-rpath,'+str(lib.parent),'-o',binary],check=True,timeout=120)
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(obj),XDG_CACHE_HOME=str(obj/'cache'),PS2_GPU_BACKEND='vulkan',
               PS2_GPU_FALLBACK='1',PS2_TILE_THREAD='0',PS2_GPU_SUBMIT_THREAD='0',PS2_DECODE_CACHE='0')
    run = subprocess.run([binary,'--cross-bank'],env={**env,'PS2_SCALE':'1','AT1_TEST_DENSE_FEEDBACK':'1'},
                         text=True,capture_output=True,timeout=120)
    print(run.stdout, end='', flush=True)
    if run.returncode or 'Validation Error' in run.stderr:
        raise RuntimeError(f'cross-bank exit {run.returncode}\n{run.stderr}')
    for scale in ('1', '2'):
        paths = []
        for route in ('reference', 'native'):
            out = obj/f'{scale}-{route}.vram'
            run = subprocess.run([binary,out,route,*fixture],env={**env,'PS2_SCALE':scale},
                                 text=True,capture_output=True,timeout=120)
            print(run.stdout, end='', flush=True)
            if run.returncode or 'Validation Error' in run.stderr:
                raise RuntimeError(f'{scale=} {route=} exit {run.returncode}\n{run.stderr}')
            paths.append(out)
        a, b = (p.read_bytes() for p in paths)
        assert a == b, f'SCALE={scale}: final raw VRAM differs'
        print(f'SCALE={scale}: {len(a)} identical raw VRAM bytes, SHA-256 {hashlib.sha256(a).hexdigest()}', flush=True)


if __name__ == '__main__':
    main()
