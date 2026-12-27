#!/usr/bin/env python3
"""Offscreen production blit WGSL regression on the game's Vulkan SDK.
Optional --names DIR consumes private 256x72 RGBA GS-alpha (0..128) captures.
"""
import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess

from native_fixture_build import core_includes
from vulkan_fixture import ROOT, library_path

os.environ.setdefault('XDG_RUNTIME_DIR', '/tmp')
os.environ.setdefault('MESA_SHADER_CACHE_DIR', '/tmp/at1-mesa-cache')
import numpy as np


def area_axis(a, n, axis):
    """Independent rational interval oracle: integer overlaps, separable integral."""
    a = np.moveaxis(a, axis, 0)
    m = a.shape[0]
    lo = np.arange(n, dtype=np.int64) * m
    hi = lo + m
    first = lo // n
    result = np.zeros((n,) + a.shape[1:], dtype=np.float64)
    for k in range((m + n - 1) // n + 1):
        i = first + k
        weight = np.maximum(0, np.minimum(hi, (i+1)*n) - np.maximum(lo, i*n))
        result += a[np.minimum(i,m-1)] * (weight / m).reshape((n,)+(1,)*(a.ndim-1))
    return np.moveaxis(result, 0, axis)


def oracle(a, w, h):
    return area_axis(area_axis(a[:,:,:3], w, 1), h, 0)


def reconstruction_axis(source, n, axis):
    """Average linear samples at evenly spaced points in each output interval."""
    source = np.moveaxis(source, axis, 0)
    ratio = len(source) / n
    grid = min(6, max(2, int(np.ceil(ratio)) + 1))
    result = np.zeros((n, *source.shape[1:]), dtype=np.float64)
    # Process a strip at a time to bound temporary memory on full UHD captures.
    for first in range(0, n, 128):
        strip = result[first:first + 128]
        pixels = np.arange(first, first + len(strip))
        for subpixel in range(grid):
            position = (pixels + (subpixel + 0.5) / grid) * ratio - 0.5
            left = np.floor(position).astype(int)
            weight = (position - left).reshape((-1,) + (1,) * (source.ndim - 1))
            low = source[left.clip(0, len(source) - 1)]
            high = source[(left + 1).clip(0, len(source) - 1)]
            strip += low * (1 - weight) + high * weight
        strip /= grid
    return np.moveaxis(result, 0, axis)


def reconstruction(source, w, h):
    colors = reconstruction_axis(reconstruction_axis(source, w, 1), h, 0)
    return np.rint(colors).clip(0, 255).astype(np.uint8)


def fixture(w,h,names):
    y,x=np.indices((h,w), dtype=np.uint32)
    a=np.empty((h,w,4),np.uint8)
    a[:,:,0]=(x//17*37+y//23*11)%256
    a[:,:,1]=(x//31*19+y//7*29)%256
    a[:,:,2]=(x//5*53+y//37*17)%256
    a[:,:,3]=255
    # Isolated 1-source-pixel bars exercise unity X and rational Y without noise.
    a[20:100,20:120,:3]=0; a[20:100,50,:3]=255
    a[110:190,20:120,:3]=0; a[150,20:120,:3]=255
    if names:
        for i,p in enumerate(sorted(names.glob('name-*.rgba'))):
            glyph=np.frombuffer(p.read_bytes(),np.uint8).reshape(72,256,4)
            alpha=glyph[:,:,3:4].astype(np.float64)/128
            a[300+i*80:372+i*80,300:556,:3]=np.rint(glyph[:,:,:3]*alpha+np.array([16,30,46])*(1-alpha)).astype(np.uint8)
    return a


class VulkanBlit:
    class Params(ctypes.Structure):
        _fields_ = [(name, ctypes.c_uint32) for name in
                    ('source_width', 'source_height', 'target_width', 'target_height', 'options')]
    Scissor = ctypes.c_uint32 * 4

    def __init__(self, out, *, bgra=False, srgb=False):
        vulkan = library_path()
        fixture_library = out / 'native-blit.so'
        source = ROOT / 'tests/native_blit_vulkan.cpp'
        subprocess.run([
            *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O2',
            '-Wall', '-Wextra', '-Werror', '-shared', '-fPIC',
            *('-I' + str(path) for path in core_includes()),
            str(source), str(vulkan), f'-Wl,-rpath,{vulkan.parent}',
            '-o', str(fixture_library),
        ], check=True, timeout=90)
        lib = ctypes.CDLL(str(fixture_library))
        lib.blit_open_format.argtypes = [ctypes.c_int, ctypes.c_int]
        lib.blit_open_format.restype = ctypes.c_void_p
        lib.blit_close.argtypes = [ctypes.c_void_p]
        lib.blit_close.restype = None
        lib.blit_adapter.argtypes = [ctypes.c_void_p]
        lib.blit_adapter.restype = ctypes.c_char_p
        lib.blit_error.restype = ctypes.c_char_p
        lib.blit_read.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(self.Params),
                                  ctypes.POINTER(ctypes.c_uint32), ctypes.POINTER(ctypes.c_uint32),
                                  ctypes.c_void_p, ctypes.c_int]
        lib.blit_read.restype = ctypes.c_int
        lib.blit_project_region.argtypes = [ctypes.POINTER(self.Params),
                                           ctypes.POINTER(ctypes.c_uint32), ctypes.POINTER(ctypes.c_uint32)]
        lib.blit_project_region.restype = ctypes.c_int
        self.bgra = bgra
        self.lib = lib
        self.handle = lib.blit_open_format(int(bgra), int(srgb))
        if not self.handle:
            raise RuntimeError(lib.blit_error().decode())
        self.adapter = {'device': lib.blit_adapter(self.handle).decode(), 'backend_type': 'Vulkan'}

    def projected_region(self, sw, sh, w, h, options, source_box):
        params = self.Params(sw, sh, w, h, options)
        source = self.Scissor(*source_box)
        scissor = self.Scissor()
        kind = self.lib.blit_project_region(ctypes.byref(params), source, scissor)
        return kind, tuple(scissor)

    def close(self):
        self.lib.blit_close(self.handle)

    def __call__(self, a, w, h, scissor=None, *, options=0, general=False, drawable=None):
        sh, sw, _ = a.shape
        params = self.Params(sw, sh, w, h, options)
        crop = self.Scissor(*scissor) if scissor else None
        dw, dh = drawable or (w, h)
        extent = (ctypes.c_uint32 * 2)(dw, dh) if drawable else None
        pixels = np.empty((dh, dw, 4), dtype=np.uint8)
        if not self.lib.blit_read(self.handle, a.ctypes.data, ctypes.byref(params), crop, extent,
                                  pixels.ctypes.data, int(general)):
            raise RuntimeError(self.lib.blit_error().decode())
        return pixels


def check_pixels(render, args):
    records=[]
    a=fixture(3840,2688,args.names) if not args.smoke else None
    for w,h in ([] if args.smoke else [(2560,1440),(3840,2160)]):
        expected=oracle(a,w,h)
        got=render(a,w,h)
        err=np.abs(got[:,:,:3].astype(float)-expected)
        assert err.max()<=1.001,(w,h,err.max())
        assert np.all(got[:,:,3]==255)
        records.append({'output':[w,h],'max_error_lsb':float(err.max())})
        reference=reconstruction(a,w,h)
        reference_error=np.abs(reference[:,:,:3].astype(float)-expected)
        assert reference_error.max()>10
        records[-1]['non_area_reference_max_error_lsb']=float(reference_error.max())
        if w==3840:
            assert np.all(got[20:70,50,:3]==255)
            assert np.all(got[20:70,49,:3]==0)
            assert np.any(reference[20:70,49,:3]!=0), 'Point reconstruction must blur unity-X bar'
        if w==2560 and args.names:
            reference[150:220,190:390].tofile(args.out/'qhd-name-before.rgba')
            got[150:220,190:390].tofile(args.out/'qhd-name-after.rgba')
        print('PASS full frame',w,h,flush=True)
    # Exact 8:1 limit, odd integer edges, unchanged >8 and mixed-axis fallback.
    rng=np.random.default_rng(17)
    for sw,sh,w,h,area in [(64,56,8,7,True),(39,33,17,13,True),(81,79,8,7,False),(37,17,19,29,False)]:
        a=rng.integers(0,256,(sh,sw,4),dtype=np.uint8);a[:,:,3]=255
        got=render(a,w,h)
        if area: assert np.max(np.abs(got[:,:,:3]-oracle(a,w,h)))<=1.001
        else: assert np.array_equal(got,reconstruction(a,w,h))
        crop=render(a,w,h,scissor=(1,1,w-2,h-2));assert np.array_equal(crop[1:-1,1:-1],got[1:-1,1:-1]);assert np.all(crop[0]==0) and np.all(crop[-1]==0)
        records.append({'source':[sw,sh],'output':[w,h],'area':area,'scissor':'PASS'})
    # The primary player's output-driven flag takes a different resolve path.
    # Include rounded viewport dimensions beside each exact user-facing ratio.
    for sw, sh, w, h in [(60, 44, 60, 44), (75, 55, 60, 44), (90, 66, 60, 44),
                          (120, 88, 60, 44), (77, 57, 61, 45), (92, 68, 61, 45),
                          (75, 56, 60, 44), (37, 17, 19, 29), (64, 56, 8, 7)]:
        source = rng.integers(0, 256, (sh, sw, 4), dtype=np.uint8)
        pixels = render(source, w, h, options=0x80000000)
        expected = oracle(source, w, h)
        error = float(np.abs(pixels[:, :, :3] - expected).max())
        assert error <= 0.501, (sw, sh, w, h, error)
        assert np.all(pixels[:, :, 3] == 255)
        # Production may use the general kernel when a fractional surface
        # program is unavailable. Both entry points must agree at the byte
        # level for 5:4 and 3:2, whose rational weights have odd denominators,
        # and for 2:1, including its half-byte ties.
        if (4*sw == 5*w and 4*sh == 5*h) or (2*sw == 3*w and 2*sh == 3*h) or (sw == 2*w and sh == 2*h):
            general = render(source, w, h, options=0x80000000, general=True)
            assert np.array_equal(general, pixels), (sw, sh, w, h, "fractional/general")
        records.append({'output_driven': True, 'source': [sw, sh], 'output': [w, h],
                        'max_error_lsb': error})
    # Outside the integer-resolve admission range, both output modes retain
    # the bounded reconstruction. Exercise mixed-axis and >8:1 cases.
    for sw, sh, w, h in [(81,79,8,7), (81,7,8,19)]:
        source = rng.integers(0,256,(sh,sw,4),dtype=np.uint8)
        source[:,:,3] = 255
        expected = reconstruction(source,w,h)
        assert np.array_equal(render(source,w,h,options=0x80000000),expected)
        records.append({'source':[sw,sh], 'output':[w,h], 'bounded_reduction':'PASS'})
    records.extend(check_projected_regions(render))
    return records


def check_crisp_double(render):
    # A drawable with pillar/letterbox bars must retain the fitted sampling
    # phase, even when a repaint begins partway through a doubled texel.
    rng = np.random.default_rng(1280)
    records = []
    for sw, sh, drawable in [(47, 31, (97, 62)), (48, 36, (96, 79)), (640, 360, (1280, 720))]:
        w, h = sw*2, sh*2
        dw, dh = drawable
        x, y = (dw-w)//2, (dh-h)//2
        source = rng.integers(0, 256, (sh, sw, 4), dtype=np.uint8)
        chart = source[:, :, [2, 1, 0, 3] if render.bgra else [0, 1, 2, 3]].copy()
        chart[:, :, 3] = 255
        chart = chart.repeat(2, axis=0).repeat(2, axis=1)
        for clip in (None, (x+1, y+1, w-3, h-5)):
            expected = np.zeros((dh, dw, 4), dtype=np.uint8)
            sx, sy, cw, ch = clip or (x, y, w, h)
            expected[sy:sy+ch, sx:sx+cw] = chart[sy-y:sy-y+ch, sx-x:sx-x+cw]
            for general in (False, True):
                frame = render(source, w, h, scissor=clip, drawable=drawable,
                               general=general, options=0x80000000)
                assert np.array_equal(frame, expected), (sw, sh, drawable, general, clip, "2x crisp")
        records.append({"crisp_double": [sw, sh], "drawable": drawable})
    return records


def check_double_area(render, smoke):
    # The dedicated 2:1 program must agree with the general fallback,
    # including byte ties under both UNORM swapchain formats.
    rng = np.random.default_rng(9182)
    cases = [(1, 1), (64, 64), (61, 45), (641, 361)]
    if not smoke:
        cases.append((1920, 1080))
    records = []
    for w, h in cases:
        source = rng.integers(0, 256, (2*h, 2*w, 4), dtype=np.uint8)
        # 2x2 byte totals of 4n+2 are exact half-byte ties. Put a whole
        # row of such blocks beside independent random examples.
        colors = np.arange(w, dtype=np.uint32) % 255
        source[0:2, 0::2, :3] = colors[None, :, None]
        source[0:2, 1::2, :3] = colors[None, :, None] + 1
        for scissor in (None, (0, 0, max(1,w//2), max(1,h//2))):
            exact = render(source, w, h, scissor=scissor, options=0x80000000)
            fallback = render(source, w, h, scissor=scissor, options=0x80000000, general=True)
            assert np.array_equal(exact, fallback), (w, h, scissor, "2:1/general")
        records.append({"double_area_exact": [w, h], "pixels": w*h, "scissor": "PASS"})
    return records


def check_projected_regions(render):
    # Compare complete GPU output with a scissored redraw of the same pixels.
    # A rectangle is not a proof if any fragment outside it changes. Include
    # nonzero retained content, a black attachment clear, and every look bit.
    rng = np.random.default_rng(721)
    cases = [(60,44,60,44,0), (75,55,60,44,0), (90,66,60,44,0),
             (120,88,60,44,0), (77,57,61,45,0), (37,17,19,29,0),
             (128,112,16,14,0)]
    cases += [(37,29,61,47,look) for look in range(8)]
    cases += [(37,29,37,61,look) for look in (0,1,4,5)]
    records = []
    for sw,sh,w,h,look in cases:
        options = 0x80000000 | look
        # A corner and an interior patch exercise clamping as well as both
        # signs of the directional reconstruction taps.
        for sx,sy in ((0,0), (sw//2-2,sh//2-2), (sw-4,sh-4)):
            source_box = (sx,sy,4,4)
            kind, crop = render.projected_region(sw,sh,w,h,options,source_box)
            assert kind == 2, (sw,sh,w,h,look,source_box,kind,crop)
            x,y,cw,ch = crop
            assert 0 <= x < x+cw <= w and 0 <= y < y+ch <= h
            old = rng.integers(0,256,(sh,sw,4),dtype=np.uint8)
            old[:,:,3] = 255
            new = old.copy()
            new[sy:sy+4,sx:sx+4,:3] = rng.integers(0,256,(4,4,3),dtype=np.uint8)
            previous = render(old,w,h,options=options)
            full = render(new,w,h,options=options)
            partial = render(new,w,h,scissor=crop,options=options)
            combined = previous.copy()
            combined[y:y+ch,x:x+cw] = partial[y:y+ch,x:x+cw]
            assert np.array_equal(combined,full), (sw,sh,w,h,look,source_box,"retained damage")
            black = np.zeros_like(new)
            black[:,:,3] = 255
            black[sy:sy+4,sx:sx+4] = new[sy:sy+4,sx:sx+4]
            full = render(black,w,h,options=options)
            partial = render(black,w,h,scissor=crop,options=options)
            # The fixture clears alpha to zero; production clears to one.
            # Compare exactly the RGB result, then the drawn alpha region.
            assert np.array_equal(partial[:,:,:3],full[:,:,:3]), (sw,sh,w,h,look,source_box,"black proof")
            assert np.array_equal(partial[y:y+ch,x:x+cw,3],full[y:y+ch,x:x+cw,3])
        records.append({'source':[sw,sh], 'output':[w,h], 'look':look, 'projected_region':'PASS'})
    assert render.projected_region(100,80,100,80,0x80000000,(2,2,0,0))[0] == 1
    assert render.projected_region(100,80,100,80,0x80000000,(99,79,2,2))[0] == 0
    assert render.projected_region(100,80,100,80,0x80000000,(0,0,100,80))[0] == 0
    assert render.projected_region(801,640,100,80,0x80000000,(1,1,1,1))[0] == 0
    assert render.projected_region(100,80,100,80,0,(1,1,1,1))[0] == 0
    return records


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--names', type=Path)
    parser.add_argument('--smoke', action='store_true', help='Skip only the large QHD/UHD captures')
    parser.add_argument('--out', type=Path, default=Path('/tmp/at1-blit-test'))
    args = parser.parse_args()
    if args.smoke and args.names:
        parser.error('--names requires the full-frame tests')
    args.out = args.out.resolve()
    args.out.mkdir(parents=True, exist_ok=True)
    shader_dir = ROOT / 'upstream/runtime/core/engine/vulkan/shaders'
    shaders = sorted(shader_dir.glob('blit*'))
    bindings = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in shaders}
    bindings['renderer_library'] = hashlib.sha256(library_path().read_bytes()).hexdigest()
    render = VulkanBlit(args.out)
    try:
        records = check_pixels(render, args)
        records.extend(check_double_area(render, args.smoke))
        records.extend(check_crisp_double(render))
    finally:
        render.close()
    bgra_output = args.out / "bgra"
    bgra_output.mkdir(exist_ok=True)
    bgra = VulkanBlit(bgra_output, bgra=True)
    try:
        records.extend(dict(row, format="BGRA8Unorm") for row in check_double_area(bgra, args.smoke))
        records.extend(dict(row, format="BGRA8Unorm") for row in check_crisp_double(bgra))
    finally:
        bgra.close()
    # sRGB encoding and very large viewports expose interpolation round-off
    # at byte thresholds. They must retain the general reconstruction.
    srgb_out = args.out / "srgb"
    srgb_out.mkdir(exist_ok=True)
    srgb = VulkanBlit(srgb_out, srgb=True)
    try:
        rng = np.random.default_rng(885)
        source = rng.integers(0, 256, (361, 641, 4), dtype=np.uint8)
        assert np.array_equal(srgb(source,1282,722,options=0x80000000),
                              srgb(source,1282,722,general=True,options=0x80000000))
        records.append({"crisp_double_fallback": [641, 361], "format": "RGBA8UnormSrgb"})
    finally:
        srgb.close()
    report={'adapter':render.adapter,'graphics':'native-vulkan','shader_sha256':bindings,'comparison':'independent area integration and bounded bilinear reconstruction','private_names':bool(args.names),'smoke':args.smoke,'results':records,'native_texture':'all cases read the independent source texture','scope':'Offscreen production vertex and fragment shaders'}
    (args.out/'report.json').write_text(json.dumps(report,indent=2));print(json.dumps(report,indent=2))
if __name__=='__main__':main()
