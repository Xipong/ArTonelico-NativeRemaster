#!/usr/bin/env python3
"""Read back the complete shipping window UI shader with real C++ packet encoding.

The reference integrates original source cells in physical pixel footprints,
independently of the packed GPU ABI. No retail assets, live game or physical
GPU acceptance is implied. Missing dependencies/backend fail this command.
"""
from __future__ import annotations
import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import math
import struct
import shlex
import subprocess
import sys

from vulkan_fixture import HEADERS, ROOT, library_path

CORE_INCLUDE = ROOT / 'upstream/runtime/core/runtime/include'
UI_HEADERS = [CORE_INCLUDE / 'ps2' / name for name in
              ('camera_projection.hpp', 'ui_coordinates.hpp', 'hud_layout.hpp')]
UI_HEADERS += [ROOT / 'native' / name for name in
               ('at1_camera_projection.hpp', 'at1_ui_coordinates.hpp', 'at1_ui_layout_data.hpp', 'at1_window_ui.hpp')]
SHADER_ROOT=ROOT/'upstream/runtime/core/engine/vulkan'
SHADER_SOURCES=[SHADER_ROOT/'shaders'/name for name in
                ('window_ui.vert','window_ui.frag','window_ui_common.glsl')] + [SHADER_ROOT/'build.rs']
PROBE_SOURCES = [ROOT/'tests/window_ui_vulkan.cpp', ROOT/'tests/vulkan_offscreen.hpp',
                 HEADERS/'at1/vulkan.h']
BACKENDS = {'vulkan': 'Vulkan', 'vulkan-cpu': 'Vulkan'}


class WindowReadback:
    Surface = ctypes.c_float * 4
    Scissor = ctypes.c_uint32 * 4

    def __init__(self, work, backend):
        vulkan = library_path()
        if os.name == 'nt':
            probe = work / 'window-ui-vulkan.dll'
            flags = ['-shared']
            import_library = vulkan.with_name('libat1_vulkan.dll.a')
            link = [str(import_library if import_library.is_file() else vulkan)]
        else:
            macos = sys.platform == 'darwin'
            probe = work / ('window-ui-vulkan.dylib' if macos else 'window-ui-vulkan.so')
            flags = ['-dynamiclib' if macos else '-shared', '-fPIC']
            link = [str(vulkan), f'-Wl,-rpath,{vulkan.parent}']
        subprocess.run([
            *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O2',
            '-Wall', '-Wextra', '-Werror', *flags, '-I' + str(HEADERS),
            '-I' + str(ROOT/'native'), '-I' + str(CORE_INCLUDE), str(PROBE_SOURCES[0]), *link, '-o', str(probe),
        ], check=True, timeout=90)
        if os.name == 'nt':
            with os.add_dll_directory(str(vulkan.parent)):
                self.lib = ctypes.CDLL(str(probe))
        else:
            self.lib = ctypes.CDLL(str(probe))
        self.lib.window_open.argtypes = [ctypes.c_char_p]
        self.lib.window_open.restype = ctypes.c_void_p
        self.lib.window_close.argtypes = [ctypes.c_void_p]
        self.lib.window_close.restype = None
        self.lib.window_adapter.argtypes = [ctypes.c_void_p]
        self.lib.window_adapter.restype = ctypes.c_char_p
        self.lib.window_error.restype = ctypes.c_char_p
        self.lib.window_read.argtypes = [
            ctypes.c_void_p, ctypes.c_int,
            ctypes.POINTER(ctypes.c_float), ctypes.c_uint, ctypes.c_uint,
            ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_uint32), ctypes.c_uint32, ctypes.c_void_p,
        ]
        self.lib.window_read.restype = ctypes.c_int
        self.handle = self.lib.window_open(backend.encode())
        if not self.handle:
            raise RuntimeError(self.lib.window_error().decode())
        self.adapter = {'device': self.lib.window_adapter(self.handle).decode(),
                        'backend_type': BACKENDS[backend]}
        self.work = work

    def close(self):
        self.lib.window_close(self.handle)

    def __call__(self, fmt, width, height, canvas, *, fit=None, draws=None, logical=None):
        import numpy as np
        draw_bytes = (self.work/'draws.bin').read_bytes() if draws is None else bytes(draws)
        atlas = (self.work/'atlas.bin').read_bytes()
        surface = self.Surface(width, height, *(canvas['logical'] if logical is None else logical))
        scissor = self.Scissor(*fit) if fit is not None else None
        pixels = np.empty((height, width, 4), dtype=np.uint8)
        bgra = fmt == 'bgra8unorm'
        if not self.lib.window_read(
            self.handle, bgra, surface, width, height,
            draw_bytes, len(draw_bytes), atlas, len(atlas), scissor,
            canvas.get('first_instance', 0), pixels.ctypes.data,
        ):
            raise RuntimeError(self.lib.window_error().decode())
        return pixels[..., [2, 1, 0, 3]] if bgra else pixels


def reference(canvas,width,height):
    import numpy as np
    result=np.zeros((height,width,4),np.uint8)
    scale=np.array([width,height,width,height])/np.tile(canvas['logical'],2)
    for draw in canvas['draws']:
        bounds=np.asarray(draw['bounds'])*scale
        left,top,right,bottom=bounds
        x0,y0=np.maximum(0,np.floor(bounds[:2]).astype(int))
        x1,y1=np.minimum([width,height],np.ceil(bounds[2:]).astype(int))
        if x1<=x0 or y1<=y0:continue
        rgba=np.array([(draw['rgba']>>shift)&255 for shift in (0,8,16,24)])/255
        if draw['kind']=='fill' and np.array_equal(bounds,[0,0,width,height]) and rgba[3]==1:
            result[:]=np.rint(rgba*255).astype(np.uint8)
            continue
        px=np.arange(x0,x1);py=np.arange(y0,y1)
        wx=np.maximum(0,np.minimum(px+1,right)-np.maximum(px,left))
        wy=np.maximum(0,np.minimum(py+1,bottom)-np.maximum(py,top))
        coverage=wy[:,None]*wx[None,:]
        if draw['kind']=='fill':
            alpha=coverage
            rgb=np.broadcast_to(rgba[:3],(*coverage.shape,3))
        else:
            sw,sh=draw['size']
            if draw['kind']=='glyph':
                source_alpha=np.array(draw['alpha'],float).reshape(sh,sw)/15
                source_rgb=np.ones((sh,sw,3))
                u0,v0,u1,v1=0,0,sw,sh
            else:
                pixels=np.array(draw['pixels'],np.uint32).reshape(sh,sw)
                source_alpha=((pixels>>24)&255)/255
                source_rgb=np.stack([(pixels>>shift)&255 for shift in (0,8,16)],axis=2)/255
                u0,v0,u1,v1=draw['uv']
            if draw.get('nearest',False):
                tx=u0+(np.clip(px+.5,left,right)-left)*(u1-u0)/(right-left)
                ty=v0+(np.clip(py+.5,top,bottom)-top)*(v1-v0)/(bottom-top)
                # These fixture coordinates are rational; double arithmetic
                # must not turn an exact mirrored midpoint texel into n-eps.
                tx=np.where(np.abs(tx-np.rint(tx))<1e-10,np.rint(tx),tx)
                ty=np.where(np.abs(ty-np.rint(ty))<1e-10,np.rint(ty),ty)
                ix=np.clip(np.floor(tx).astype(int),0,sw-1)
                iy=np.clip(np.floor(ty).astype(int),0,sh-1)
                alpha=source_alpha[iy[:,None],ix[None,:]]*coverage
                rgb=source_rgb[iy[:,None],ix[None,:]]*rgba[:3]
            else:
                # Project each ORIGINAL source cell to output, clip that cell
                # against the quad, then intersect each physical output pixel.
                x=left+(np.arange(sw+1)-u0)*(right-left)/(u1-u0)
                y=top+(np.arange(sh+1)-v0)*(bottom-top)/(v1-v0)
                xl=np.maximum(left,np.minimum(x[:-1],x[1:]));xr=np.minimum(right,np.maximum(x[:-1],x[1:]))
                yt=np.maximum(top,np.minimum(y[:-1],y[1:]));yb=np.minimum(bottom,np.maximum(y[:-1],y[1:]))
                mx=np.maximum(0,np.minimum(px[:,None]+1,xr)-np.maximum(px[:,None],xl))
                my=np.maximum(0,np.minimum(py[:,None]+1,yb)-np.maximum(py[:,None],yt))
                alpha=my@source_alpha@mx.T
                premult=np.stack([my@(source_rgb[...,i]*source_alpha)@mx.T for i in range(3)],axis=2)
                rgb=np.divide(premult,alpha[...,None],out=np.zeros_like(premult),where=alpha[...,None]>0)*rgba[:3]
        alpha=np.clip(alpha*rgba[3],0,1)
        destination=result[y0:y1,x0:x1].astype(float)/255
        blended=rgb*alpha[...,None]+destination[...,:3]*(1-alpha[...,None])
        out_alpha=alpha+destination[...,3]*(1-alpha)
        result[y0:y1,x0:x1]=np.clip(np.rint(np.concatenate([blended,out_alpha[...,None]],axis=2)*255),0,255).astype(np.uint8)
    return result


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir',type=Path,required=True)
    parser.add_argument('--backend', choices=BACKENDS, default='vulkan')
    args=parser.parse_args();work=args.work_dir.resolve();work.mkdir(parents=True,exist_ok=True)
    paths=[*SHADER_SOURCES,*UI_HEADERS,
           ROOT/'tests/window_ui_gpu_fixture.cpp',*PROBE_SOURCES,Path(__file__)]
    hashes={str(path.relative_to(ROOT)):hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}
    fixture=work/('window-ui-fixture.exe' if os.name == 'nt' else 'window-ui-fixture')
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O2','-I'+str(ROOT/'native'),
                    '-I'+str(CORE_INCLUDE),str(ROOT/'tests/window_ui_gpu_fixture.cpp'),'-o',str(fixture)],check=True)
    render = WindowReadback(work, args.backend)
    try:
        report = check_pixels(render, fixture, work, hashes)
    finally:
        render.close()
    if hashes!={str(path.relative_to(ROOT)):hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}:
        raise RuntimeError('source changed during acceptance')
    (work/'report.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report,indent=2))


def check_pixels(render, fixture, work, hashes):
    import numpy as np

    report={'scope':'shipping full-window SPIR-V + actual C++ Packet encoder; source-cell coverage/nearest oracle, no game acceptance',
            'adapter':render.adapter,'graphics':'native-vulkan','source_sha256':hashes,'cases':[]}
    # Both surface formats, full window/aspect changes, high DPI and fractional
    # display scale. The 4K page still uses its owned24/96 source glyphs directly.
    cases=[(1280,720,1280,720),(1920,1080,1920,1080),(2560,1440,1280,720),
           (3840,2160,1920,1080),(1440,1080,1440,1080),(1921,1081,1281,721)]
    for width,height,cw,ch in cases:
        subprocess.run([str(fixture),str(work),str(width),str(height),str(cw),str(ch)],check=True,capture_output=True,text=True)
        canvas=json.loads((work/'reference.json').read_text());want=reference(canvas,width,height)
        for fmt in ['rgba8unorm','bgra8unorm']:
            got=render(fmt,width,height,canvas)
            error=np.abs(got.astype(np.int16)-want.astype(np.int16))
            bad=np.max(error,axis=2)>2
            if np.any(bad):
                yy,xx=np.nonzero(bad)
                details=[{'xy':[int(x),int(y)],'actual':got[y,x].tolist(),'expected':want[y,x].tolist()} for x,y in zip(xx[:12],yy[:12])]
                raise AssertionError((width,height,fmt,int(error.max()),int(bad.sum()),details))
            report['cases'].append({'drawable':[width,height],'client':[cw,ch],'logical':canvas['logical'],'format':fmt,
                                    'pixels':width*height,'max_rgba_error':int(error.max()),'mismatch_pixels':int(bad.sum())})
            print(f'PASS {width}x{height} {fmt}: {width*height} pixels, max error {error.max()}',flush=True)
    # A source640x448 mapping and producer-style early rounding must both fail
    # the same source oracle. These controls establish what the readback proves.
    width,height,cw,ch=1920,1080,1920,1080
    subprocess.run([str(fixture),str(work),str(width),str(height),str(cw),str(ch)],check=True,capture_output=True,text=True)
    canvas=json.loads((work/'reference.json').read_text());want=reference(canvas,width,height)
    # Perturb only input packets: the negative controls now execute the
    # identical build-validated production program instead of compiling WGSL.
    original=(work/'draws.bin').read_bytes()
    rounded=bytearray(original)
    ignored_uv=bytearray(original)
    for offset in range(0,len(original),48):
        bounds=struct.unpack_from('<4f',original,offset)
        rounded_bounds=tuple(map(math.floor,bounds))
        if rounded_bounds[2]>rounded_bounds[0] and rounded_bounds[3]>rounded_bounds[1]:
            struct.pack_into('<4f',rounded,offset,*rounded_bounds)
        side,_,image_height=struct.unpack_from('<3I',original,offset+20)
        if side & 0x80000000:
            struct.pack_into('<4f',ignored_uv,offset+32,0,0,side&0x0fffffff,image_height)
    mutations={
        'source640x448':dict(logical=[640.0,448.0]),
        'rounded-logical-origin':dict(draws=rounded),
        'ignored-image-uv':dict(draws=ignored_uv),
    }
    report['negative_controls']=[]
    for name,kwargs in mutations.items():
        got=render('rgba8unorm',width,height,canvas,**kwargs)
        count=int(np.count_nonzero(np.max(np.abs(got.astype(np.int16)-want.astype(np.int16)),axis=2)>2))
        if count==0:raise AssertionError('undetected regression: '+name)
        report['negative_controls'].append({'mutation':name,'mismatch_pixels':count});print(f'PASS rejected {name}: {count} mismatching pixels',flush=True)
    report['cases_passed']=len(report['cases']);report['pixels_checked']=sum(c['pixels'] for c in report['cases'])
    return report


if __name__=='__main__':main()
