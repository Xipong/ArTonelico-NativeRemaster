#!/usr/bin/env python3
"""Asset-free Vulkan readback of the production native widescreen scene.

Requires a POSIX C++20 compiler, numpy, and wgpu-native 29.0.1.1. The shipped
headers are used; supply the existing shared library with --wgpu-library.
This proves raw GS and direct native-only triangle rendering. It does not
execute a guest VU program or establish full retail scene visibility.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

import numpy as np
from gs_date24_native import function

ROOT=Path(__file__).resolve().parents[1]
R=ROOT/'upstream/runtime/runtime'
G=R/'src/gs/gpu'


def verify_native_vu(directory):
    # Independent source-space triangles and barycentric texture interpolation;
    # no production projection, clipping or material helper is used here.
    cases={
        'left-fringe':(-96,48,64,64,[220,80,40],None,0),
        'right-fringe':(672,48,64,64,[40,180,220],None,0),
        'partial-left':(-36,144,96,80,[71,121,211],None,0),
        'partial-right':(604,144,104,88,[211,91,171],None,0),
        'clip-left':(-36,240,96,80,[211,201,51],(8,40,0,448),0),
        'clip-right':(604,240,104,88,[51,211,201],(620,640,0,448),0),
        'clip-y':(-80,96,64,80,[110,220,70],(None,None,110,140),0),
        'texture-fringe':(-80,336,64,64,None,None,1),
        'texture-partial':(-20,336,64,64,None,(0,32,0,448),1),
        'texture-stq':(-24,336,64,64,None,None,2),
        'alternate-context':(-36,240,96,80,[81,191,221],None,0),
    }
    rejected=('outside-left','outside-right','above-y','below-y','unsupported',
              'short-count','wrong-offset','alternate-wrong-offset')
    counts={};texels={};negative=[]

    def check(name,w,h,wide,case=None):
        actual=np.fromfile(directory/(name+'.rgba'),np.uint8).reshape(h,(w+63)//64*64,4)[:,:w,:3]
        expected=np.broadcast_to(np.array([10,20,30],np.uint8),(h,w,3)).copy()
        stable=np.ones((h,w),dtype=bool)
        if case is not None:
            left,top,width,height,color,clip,texture=case
            assert wide
            x=((np.arange(w)+0.5)*640/w-80)*4/3
            y=(np.arange(h)+0.5)*448/h
            x,y=np.meshgrid(x,y)
            a=(x-left)/width;b=(y-top)/height
            distance=np.minimum.reduce((x-left,y-top,(1-a-b)*min(width,height)))
            inside=(a>0)&(b>0)&(a+b<1)
            stable &= np.abs(distance)>1
            if clip is not None:
                x0,x1,y0,y1=clip
                if x0 is not None:
                    inside &= (x>=x0)&(x<x1)
                    stable &= (np.abs(x-x0)>1)&(np.abs(x-x1)>1)
                inside &= (y>=y0)&(y<y1)
                stable &= (np.abs(y-y0)>1)&(np.abs(y-y1)>1)
            if texture:
                if texture==1:
                    u=16*a;v=16*b
                else:
                    # The submitted STQ corners have Q=(1,2,1/2), S=(0,2,0)
                    # and T=(0,0,1/2). Perspective division happens per sample.
                    q=1+a-0.5*b
                    u=32*a/q;v=8*b/q
                stable &= ~(inside&((np.abs(u-np.round(u))<0.01)|(np.abs(v-np.round(v))<0.01)))
                expected[inside,0]=(np.clip(np.floor(u[inside]),0,15)*17).astype(np.uint8)
                expected[inside,1]=(np.clip(np.floor(v[inside]),0,15)*17).astype(np.uint8)
                expected[inside,2]=113
                texels[name]=int(len(np.unique(expected[inside&stable],axis=0)))
                assert texels[name]>=45, (name,'insufficient authored texture coverage',texels[name])
            else:
                expected[inside]=color
            assert np.count_nonzero(inside&stable)>300, (name,'missing native-only coverage')
        else:
            negative.append(name)
        mismatch=np.any(actual!=expected,axis=2)&stable
        if np.any(mismatch):
            yy,xx=np.argwhere(mismatch)[0]
            raise AssertionError((name,int(np.count_nonzero(mismatch)),int(xx),int(yy),
                                  actual[yy,xx].tolist(),expected[yy,xx].tolist()))
        counts[name]=int(np.count_nonzero(stable))

    check('native-vu-4x3-classic',896,672,False)
    for label,w,h in (('720',1280,720),('900',1600,900)):
        for name,case in cases.items():check('native-vu-'+label+'-'+name,w,h,True,case)
        for name in rejected:check('native-vu-'+label+'-'+name,w,h,True)
    check('native-vu-restored-classic',896,672,False)
    check('native-vu-reopened-left-fringe',1280,720,True,cases['left-fringe'])
    receipt=json.loads((directory/'native-vu-vram.json').read_text())
    assert receipt['canonical_bytes_per_draw']==4*1024*1024
    assert len(receipt['verified_draws'])==len(counts)==len(set(receipt['verified_draws']))
    assert set(receipt['verified_draws'])==set(counts), 'missing full VRAM comparison for a direct native draw'
    return {'stable_pixels':counts,'authored_texel_colors':texels,'direct_draws':len(counts),
            'rejected_draws':negative,'canonical_bytes_compared_per_draw':receipt['canonical_bytes_per_draw'],
            'canonical_vram_unchanged_for_every_draw':True,'partial_source_overlap_native_only':True,
            'source_scissors_preserved':True,'perspective_stq_preserved':True,
            'active_prmode_context_checked':True,'resize_and_aspect_reentry':True}


def verify(directory):
    counts={}
    def read(name,w,h):
        return np.fromfile(directory/(name+'.rgba'),np.uint8).reshape(h,(w+63)//64*64,4)[:,:w]

    def check(name,w,h,wide):
        actual=read(name,w,h)
        x=(np.arange(w)+0.5)*640/w
        if wide:
            x=(x-80)*4/3
        y=(np.arange(h)+0.5)*448/h
        x,y=np.meshgrid(x,y)
        expected=np.broadcast_to(np.array([10,20,30],np.uint8),(h,w,3)).copy()
        stable=np.ones((h,w),dtype=bool)
        for left,top,color in ((280,80,[220,78,40]),(-90,200,[40,200,80]),
                                (670,200,[60,80,220]),(800,200,[255,255,255])):
            distance=np.minimum.reduce((x-left,y-top,left+top+60-x-y))
            inside=distance>0
            expected[inside]=color
            stable &= np.abs(distance)>1
        inside=(x>=300)&(x<340)&(y>=300)&(y<320)
        expected[inside]=[70,180,200]
        for edge in (300,340): stable &= ~((np.abs(x-edge)<1)&(y>299)&(y<321))
        for edge in (300,320): stable &= ~((np.abs(y-edge)<1)&(x>299)&(x<341))
        inside=(x>=120)&(x<136)&(y>=120)&(y<136)
        expected[inside,0]=(np.floor(x[inside]-120)*17).astype(np.uint8)
        expected[inside,1]=(np.floor(y[inside]-120)*17).astype(np.uint8)
        expected[inside,2]=113
        # Floating hardware interpolants at exact texel edges are not part of
        # the oracle. Every authored texel still has a stable physical sample.
        stable &= ~(inside & ((np.abs(x-np.round(x))<0.002)|(np.abs(y-np.round(y))<0.002)))
        for edge in (120,136):
            stable &= ~((np.abs(x-edge)<0.1)&(y>119)&(y<137))
            stable &= ~((np.abs(y-edge)<0.1)&(x>119)&(x<137))
        mismatch=np.any(actual[:,:,:3]!=expected,axis=2)&stable
        if np.any(mismatch):
            yy,xx=np.argwhere(mismatch)[0]
            raise AssertionError((name,int(np.count_nonzero(mismatch)),int(xx),int(yy),
                                  actual[yy,xx].tolist(),expected[yy,xx].tolist()))
        if wide:
            for left,color in ((-90,[40,200,80]),(670,[60,80,220])):
                region=(x>left+4)&(y>204)&(x+y<left+256)
                assert np.count_nonzero(region)>200
                assert np.all(actual[:,:,:3][region]==color)
            colors=np.unique(actual[:,:,:3][inside&stable],axis=0)
            assert len(colors)==256, (name,'lost authored texels',len(colors))
        counts[name]=int(np.count_nonzero(stable))
        return actual

    source=check('source',896,672,False)
    wide=check('wide',1280,720,True)
    check('resized',1600,900,True)
    restored=check('restored',896,672,False)
    assert np.array_equal(source,restored), 'aspect change reused the wrong native image'
    source_vram=(directory/'source.vram').read_bytes()
    assert source_vram==(directory/'wide.vram').read_bytes(), 'native view changed canonical VRAM'
    identity=read('identity',1280,720)
    assert np.array_equal(identity,wide), 'identity feedback lost native fringe or changed samples'
    canvas=read('canvas',1280,720)
    assert np.array_equal(canvas,read('canvas-metadata',1280,720)), 'canvas applied the old wide metadata twice'
    assert np.array_equal(read('canvas-source',896,672),read('canvas-source-metadata',896,672)), \
        'legacy wide metadata changed a 4:3 native canvas'
    canonical_canvas=(directory/'canvas-source.vram').read_bytes()
    for name in ('canvas-source-metadata','canvas','canvas-metadata'):
        assert canonical_canvas==(directory/(name+'.vram')).read_bytes(), \
            (name,'native canvas changed canonical source geometry or pixels')
    # Interior/outer coverage of native source-space glyph and dense canvases.
    x=((np.arange(1280)+0.5)*640/1280-80)*4/3
    y=(np.arange(720)+0.5)*448/720
    inner=((y>351)&(y<357))[:,None]&((x>81)&(x<87))
    assert np.all(canvas[:,:,:3][inner]==[255,255,255])
    inner_dense=((y>351)&(y<357))[:,None]&((x>401)&(x<407))
    assert np.all(canvas[:,:,:3][inner_dense]==[20,220,230])
    outside=(((y<349)|(y>365))[:,None]|((x<79)|(x>95))) & (((y<349)|(y>359))[:,None]|((x<399)|(x>409)))
    assert np.array_equal(canvas[outside],wide[outside]), 'native canvas escaped its owned bounds'
    fallback=read('fallback',640,448)
    assert np.array_equal(fallback,read('fallback-metadata',640,448)), \
        'refused scene fallback depended on obsolete wide metadata'
    # These are original GS source positions, independent of native camera
    # projection. The forced-refusal readback must retain the full 14-pixel
    # glyph instead of the former centered 11-pixel compensated source write.
    white=np.all(fallback[:,:,:3]==[255,255,255],axis=2)
    expected_white=np.zeros((448,640),dtype=bool);expected_white[350:364,80:94]=True
    assert np.array_equal(white,expected_white), \
        ('canonical fallback glyph geometry',int(np.count_nonzero(white)))
    assert np.all(fallback[350:358,400:408,:3]==[20,220,230]), 'fallback dense canvas changed source position'
    assert np.all(fallback[350:364,130:160,:3]==[10,20,30]), 'fallback retained old wide-compensated glyph pixels'
    fade=read('fade',1280,720)
    # The PS2 blend truncates by 128; the native exact blend may differ by one
    # channel level at the card's unorm rounding tie.
    error=np.abs(fade[:,:,:3].astype(np.int16)-canvas[:,:,:3].astype(np.int16)//2)
    assert int(error.max())<=1, ('fullscreen fade coverage',int(error.max()))
    return {'stable_pixels':counts,'authored_texels':256,'canonical_bytes':len(source_vram),
            'canonical_sha256':hashlib.sha256(source_vram).hexdigest(),
            'canonical_canvas_sha256':hashlib.sha256(canonical_canvas).hexdigest(),
            'canonical_canvas_aspect_independent':True,'fallback_glyph_bounds':[80,350,94,364],
            'fallback_source_ui_unsquashed':True,'feedback_identical':True,
            'canvas_single_projection':True,'fade_max_lsb':int(error.max())}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir',type=Path,required=True)
    parser.add_argument('--wgpu-library',type=Path,required=True)
    parser.add_argument('--compiler',default=os.environ.get('CXX','c++'))
    args=parser.parse_args()
    obj=args.work_dir.resolve(); obj.mkdir(parents=True,exist_ok=True)
    library=args.wgpu_library.resolve()
    boundary=(ROOT/'tests/tim1_gs_gpu_boundaries.cpp').read_text().split('// Experimental hardware raster route')[0]
    boundary+='\nnamespace ps2 { unsigned video_options(){return 0;} namespace hitch { double thread_cpu_ms(){return 0;} }\n'
    if not re.search(r'native_pointer_presented\s*\([^)]*,[^)]*,[^)]*\)',boundary):
        boundary+='void native_pointer_presented(std::uint64_t frame,bool success,bool){native_pointer_presented(frame,success);}\n'
    boundary+='}\n'
    (obj/'boundaries.cpp').write_text(boundary)
    gs=(R/'src/gs/gs.cpp').read_text()
    memory='#include "gs/gs.hpp"\n#include <algorithm>\n#include <cstring>\nnamespace ps2::gs {\n'
    memory+='alignas(64) std::uint8_t g_memory[kMemorySize];\nstd::uint32_t g_setup_generation=0;\n'
    memory+=gs[gs.index('std::uint32_t g_off32['):gs.index('void raise(std::uint32_t bit)')]
    for signature in ('std::uint32_t bits_per_pixel(','void swizzle_tables(',
                      'std::uint32_t address32(','void mip_levels('):
        memory+=function(gs,signature)
    (obj/'memory.cpp').write_text(memory+'}\n')
    symbols=(('kHwShader','hwdraw.wgsl'),('kGsShader','gs.wgsl'),('kBlitShader','blit.wgsl'),
             ('kWindowUiShader','window_ui.wgsl'))
    (obj/'shaders.cpp').write_text('\n'.join(f'extern const char {name}[]=R"WIDE({(G/file).read_text()})WIDE";' for name,file in symbols))
    sources=[ROOT/'tests/native_widescreen_wgpu.cpp',obj/'boundaries.cpp',obj/'memory.cpp',obj/'shaders.cpp']
    sources += [G/(name+'.cpp') for name in ('hwdraw','hwstat','tiles','at1_hd_textures')]
    flags=[args.compiler,'-std=c++20','-DPS2_GPU','-O0','-ffp-contract=off','-ffunction-sections','-fdata-sections',
           *['-I'+str(p) for p in (R/'src',R/'include',ROOT/'native',ROOT/'tests/vendor/wgpu-native/include')]]
    def compile_one(source):
        target=obj/(source.stem+'.o')
        subprocess.run([*flags,'-c',str(source),'-o',str(target)],check=True,timeout=180)
        return str(target)
    with ThreadPoolExecutor(max_workers=4) as pool:
        objects=list(pool.map(compile_one,sources))
    exe=obj/'native-widescreen'
    subprocess.run([args.compiler,*objects,str(library),'-pthread','-Wl,--gc-sections',
                    '-Wl,-rpath,'+str(library.parent),'-o',str(exe)],check=True,timeout=120)
    env={k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    # A CPU Vulkan adapter is a valid shader/raster validation device. The
    # forced API still executes production WGPU, never the software GS path.
    env.update(PS2_GPU_BACKEND='vulkan',PS2_GPU_FALLBACK='1',PS2_GPU_SUBMIT_THREAD='0',
               PS2_TILE_THREAD='0',PS2_SCALE='1',PS2_GPU_SCENE_LOG='1')
    proc=subprocess.run([str(exe),str(obj)],env=env,capture_output=True,text=True,timeout=180)
    print(proc.stdout+proc.stderr,flush=True)
    if proc.returncode or 'PASS native widescreen:' not in proc.stdout or 'Validation Error' in proc.stderr:
        raise RuntimeError(f'production GPU fixture failed: {proc.returncode}')
    report={'scope':'Production raw GS and direct native-only VU triangles -> native GPU scene; no guest VU program or retail gameplay execution',
            'status':'passed','pixel_readback':verify(obj),'native_vu_readback':verify_native_vu(obj),'output':proc.stdout+proc.stderr,
            'source_sha256':{str(p.relative_to(ROOT)):hashlib.sha256(p.read_bytes()).hexdigest()
                             for p in (G/'gpu.cpp',G/'gpu.hpp',G/'hwdraw.cpp',G/'hwdraw.hpp',G/'hwdraw.wgsl',G/'gs.wgsl',G/'window_ui.wgsl',
                                       G/'at1_hud_gpu.inc',ROOT/'native/at1_native_ui.hpp',
                                       ROOT/'native/at1_hud_packets.hpp',ROOT/'native/at1_hud_bridge.hpp',
                                       ROOT/'tests/native_widescreen_wgpu.cpp',ROOT/'tests/run_native_widescreen_wgpu.py')}}
    (obj/'native-widescreen.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report,indent=2))


if __name__=='__main__':
    main()
