"""Original HiP indexed texture + 3D Shape through the native Vulkan renderer.

AT1_MODEL_GAME_DATA must point to the installed component root; set
AT1_LINUX_WGPU_ROOT to the pinned wgpu-native SDK. Retail bytes and readback
stay in memory and pipes; no game runs and no GIF/GS data is supplied.
"""
import hashlib
import math
import os
from pathlib import Path
import struct
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
ENGINE = ROOT / 'upstream/runtime/engine'
WIDTH, HEIGHT = 173, 149


def retail_model(installed):
    sys.path.insert(0, str(ROOT / 'tools'))
    try:
        from artonelico_resources import decompress_lzr, elf_segments, read_elf_index, read_fp_index
    finally:
        sys.path.pop(0)
    elf = (installed / 'boot.elf').read_bytes()
    rpk = installed / 'assets/RPK.BIN'
    assert hashlib.sha256(elf).hexdigest() == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    entries = read_elf_index(elf, rpk.stat().st_size)
    pack, = (entry for entry in entries if entry.name == 'fpack/demo_ganpeki.fp')
    segments = elf_segments(elf)

    def offset(va):
        return next(off + va - start for off, start, size in segments if start <= va < start + size)

    nv, tv, count = struct.unpack_from('<3I', elf, offset(0x409da8 + 505 * 12))
    begin = offset(nv)
    assert elf[begin:elf.index(b'\0', begin)].decode('ascii') == pack.name
    model, = (entry for entry in read_fp_index(elf, offset(tv), count, pack.size)
              if entry.name == 'lw/demo_ganpeki/flare.bin.lzr')
    with rpk.open('rb') as stream:
        stream.seek(pack.offset + model.offset)
        encoded = stream.read(model.size)
    assert len(encoded) == model.size
    resource = decompress_lzr(encoded, maximum_size=1 << 16)
    assert hashlib.sha256(resource).hexdigest() == 'c62d5ae48b80cfab58c956d3ad9a5a4d9c791ce1211e6dcf33e16f3697420b3d'
    return resource


def oracle(resource, pixels, live_delta=None):
    # Independent source offsets in the authenticated fixture; pin the local
    # rectangular topology, UV winding and identity local frame before using
    # the analytic inverse of the chosen perspective camera.
    local, stq = 0x23a0, 0x2460
    expected = [(-100, 100, 0, 1), (100, 100, 0, 1), (-100, -100, 0, 1),
                (100, 100, 0, 1), (100, -100, 0, 1), (-100, -100, 0, 1)]
    assert list(struct.iter_unpack('<4f', resource[local:local+96])) == expected
    assert list(struct.iter_unpack('<4f', resource[stq:stq+96])) == [
        ((x+100)/200, (y+100)/200, 1, 0) for x, y, _, _ in expected]
    assert struct.unpack_from('<16f', resource, 0x2550) == tuple(int(i%5==0) for i in range(16))
    indices = resource[0x290:0x2290]
    palette = list(struct.iter_unpack('<4B', resource[0x2290:0x22d0]))
    assert len(pixels) == WIDTH*HEIGHT*4
    checked = inside = 0
    seen = set()
    for py in range(HEIGHT):
        for px in range(WIDTH):
            nx = 2*(px+0.5)/WIDTH - 1
            ny = 1 - 2*(py+0.5)/HEIGHT
            if live_delta is None:
                x = 128*nx/(1-nx/8)
                y = 128*ny*(1+x/1024)
            else:
                # Independent inverse of the replay's view and authored motion.
                x = (nx*(240+live_delta/8) - live_delta + 8)/(1-nx/8)
                y = 9 - ny*(240+(x+live_delta)/8)*224/320
            if abs(max(abs(x), abs(y))-100) < 0.1:
                continue
            if max(abs(x), abs(y)) > 100:
                want = (0, 0, 0, 0)
            else:
                u, v = (x+100)*128/200, (y+100)*128/200
                if abs(u-round(u)) < 0.004 or abs(v-round(v)) < 0.004:
                    continue
                ix, iy = math.floor(u), math.floor(v)
                index = (indices[64*iy+ix//2] >> (4*(ix%2))) & 15
                r, g, b, alpha128 = palette[index]
                a = (alpha128*255+64)//128
                want = ((r*a+127)//255, (g*a+127)//255, (b*a+127)//255, a)
                inside += 1
                seen.add(index)
            at = 4*(py*WIDTH+px)
            if any(abs(actual-reference)>1 for actual, reference in zip(pixels[at:at+4], want)):
                pytest.fail(f'Vulkan output disagrees with perspective/texture oracle at ({px},{py})')
            checked += 1
    assert checked > 24_000 and inside > (5000 if live_delta is not None else 15_000) and len(seen) == 16
    return checked, inside


def compile_renderer(tmp_path, private=False):
    installed = os.environ.get('AT1_MODEL_GAME_DATA')
    sdk_root = os.environ.get('AT1_LINUX_WGPU_ROOT')
    if not installed or not sdk_root:
        pytest.skip('requires installed retail components and pinned wgpu-native SDK')
        return
    source = retail_model(Path(installed))
    sdk = Path(sdk_root)
    lib = (sdk / 'lib/libwgpu_native.so').resolve(strict=True)
    binary = tmp_path / 'native-model-tex2d'
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    extra = []
    if private:
        generated = os.environ.get('AT1_GENERATED')
        if not generated:
            pytest.skip('requires raw AT1_GENERATED for pre-VIF qualification')
        from native_model_author_extract import write_aot
        write_aot(Path(generated), (Path(installed) / 'boot.elf').read_bytes(), tmp_path)
        extra = ['-DAT1_NATIVE_MODEL_LIVE','-DAT1_NATIVE_MODEL_SHADOW=1','-mavx2','-Wno-unused-label', '-I', tmp_path,
                 '-I', ROOT / 'upstream/runtime/runtime/include',
                 '-I', ROOT / 'upstream/runtime/runtime/src/gs',
                 '-I', ROOT / 'upstream/runtime/runtime/src/gs/gpu',
                 ENGINE / 'scene_motion.cpp', ENGINE / 'wgpu_scene_playback.cpp', ENGINE / 'motion_presenter.cpp',
                 ROOT / 'upstream/runtime/runtime/src/at1_native_model_ingress.cpp']
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        *extra, '-I', ENGINE / 'include', '-I', sdk / 'include', ROOT / 'tests/native_model_tex2d_wgpu.cpp',
        ENGINE / 'wgpu_scene.cpp', ENGINE / 'material_pipeline.cpp', ENGINE / 'texture_resource_manager.cpp', ENGINE / 'wgpu_effect.cpp', ENGINE / 'scene_renderer.cpp', ENGINE / 'effect_wave.cpp',
        ENGINE / 'hse_geometry.cpp', lib, f'-Wl,-rpath,{lib.parent}', '-pthread', '-o', binary,
    ], check=True, timeout=100)
    env = {**os.environ, 'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(tmp_path / 'cache'),
           'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'}

    def render(data, *args):
        return subprocess.run([binary, *args], input=data, capture_output=True, env=env, timeout=30)

    return source, render


def test_native_model_tex2d_vulkan(tmp_path):
    source, render = compile_renderer(tmp_path)

    good = render(source)
    if good.returncode != 0:
        pytest.fail(f'native model renderer exited {good.returncode}: {good.stderr.decode(errors="replace")}')
    adapter = next((line for line in good.stderr.decode(errors='replace').splitlines()
                    if line.startswith('Vulkan adapter:')), None)
    assert adapter
    checked, inside = oracle(source, good.stdout)
    print(f'{adapter}; {checked} checked pixels, {inside} interior; all 16 palette indices')

    # Correct asset and shape; only break the material edge's image descriptor.
    mismatch = bytearray(source)
    mismatch[0x2310+3] ^= 1
    bad = render(mismatch)
    assert bad.returncode == 2 and not bad.stdout and b'Vulkan adapter:' not in bad.stderr
    # Correct binding; one authored CLUT entry changes. The resulting frame
    # must follow the independent palette oracle, not a cached/untextured draw.
    recolored = bytearray(source)
    recolored[0x2290+15*4:0x2290+16*4] = bytes((12, 224, 37, 64))
    changed = render(recolored)
    if changed.returncode != 0 or changed.stdout == good.stdout:
        pytest.fail(f'palette control did not produce a new model image: status {changed.returncode}')
    oracle(recolored, changed.stdout)


def test_native_model_live_author_vulkan(tmp_path):
    source, render = compile_renderer(tmp_path, private=True)
    images = []
    for control, delta in (('normal',18), ('move',40)):
        result = render(source, control)
        if result.returncode != 0:
            pytest.fail(f'pre-VIF qualification exited {result.returncode}: {result.stderr.decode(errors="replace")}')
        assert b'Vulkan adapter:' in result.stderr
        checked, inside = oracle(source, result.stdout, delta)
        print(f'pre-VIF {control}: {checked} checked Vulkan pixels, {inside} model pixels')
        images.append(result.stdout)
    assert images[0] != images[1]
    midpoint = render(source, 'midpoint')
    assert midpoint.returncode == 0, midpoint.stderr.decode(errors='replace')
    assert midpoint.stdout not in images
    assert midpoint.stdout != bytes((a+b)//2 for a,b in zip(*images))
    checked, inside = oracle(source, midpoint.stdout, 29)
    print(f'pre-VIF midpoint: {checked} checked Vulkan pixels, {inside} model pixels')
    ordered = {}
    for pose in ('normal', 'move', 'center', 'midpoint', 'quarter', 'slot-quarter'):
        result = render(source, 'ordered-' + pose)
        assert result.returncode == 0, result.stderr.decode(errors='replace')
        assert len(result.stdout) == WIDTH * HEIGHT * 4
        ordered[pose] = result.stdout
    assert ordered['midpoint'] == ordered['center']
    assert ordered['midpoint'] not in (ordered['normal'], ordered['move'])
    assert ordered['slot-quarter'] == ordered['quarter']
    assert ordered['slot-quarter'] not in (ordered['normal'], ordered['midpoint'], ordered['move'])

    def pixel(x, y):
        offset = 4 * (y * WIDTH + x)
        return tuple(ordered['midpoint'][offset:offset+4])
    assert pixel(0, 0) == (0, 0, 0, 0)  # clear outside authored backdrop
    assert pixel(10, 80) == (10, 45, 120, 255)  # original backdrop
    assert pixel(82, 86) == (14, 220, 30, 255)  # near cover wins even before model
    assert pixel(10, 86) == (210, 7, 190, 255)  # later depth consumer sees empty depth
    assert pixel(94, 86) != (210, 7, 190, 255)  # generated model depth rejects later pass
    recolored = bytearray(source)
    recolored[0x2290+15*4:0x2290+16*4] = bytes((12, 224, 37, 64))
    material = render(recolored, 'normal')
    if material.returncode != 0 or material.stdout == images[0]:
        pytest.fail(f'pre-VIF material control failed: status {material.returncode}')
    oracle(recolored, material.stdout, 18)
    for control in ('clipped', 'wrong-owner', 'wrong-camera', 'reset'):
        result = render(source, control)
        assert result.returncode == 2 and not result.stdout and b'Vulkan adapter:' not in result.stderr
