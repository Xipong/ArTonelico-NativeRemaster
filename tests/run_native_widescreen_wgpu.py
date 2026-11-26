#!/usr/bin/env python3
"""Asset-free Vulkan readback of the production native widescreen scene.

Requires POSIX Clang with C++20, numpy, and wgpu-native 29.0.1.1. The shipped
headers are used; supply the existing shared library with --wgpu-library.
This proves GS-emitted geometry/rendering, not earlier EE/VU visibility.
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
    assert np.array_equal(canvas,read('canvas-clipped',1280,720)), 'partial scissor incorrectly admitted wide relocation'
    assert np.array_equal(read('canvas-source',896,672),read('canvas-source-placed',896,672)), \
        'wide placement changed a 4:3 native canvas'
    canonical_canvas=(directory/'canvas-source.vram').read_bytes()
    for name in ('canvas-source-placed','canvas','canvas-placed','canvas-clipped'):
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

    # Independent rectangle coverage in logical coordinates. These opaque
    # source rectangles move only in the owned wide scene; the original
    # coordinates above must remain empty, and their canonical VRAM is equal.
    placed=read('canvas-placed',1280,720)
    expected=wide[:,:,:3].astype(np.int32).copy()
    step_x=640/1280*4/3;step_y=448/720
    coverage=np.zeros((720,1280),dtype=bool)
    for left,top,width,height,color in ((150,372,8,8,[20,220,230]),(450,360,14,14,[255,255,255])):
        wx=np.maximum(0,np.minimum(x+step_x/2,left+width)-np.maximum(x-step_x/2,left))
        wy=np.maximum(0,np.minimum(y+step_y/2,top+height)-np.maximum(y-step_y/2,top))
        alpha=np.floor(wy[:,None]*wx[None,:]/(step_x*step_y)*128+.5).astype(np.int32)
        alpha=np.clip(alpha,0,128)
        coverage|=alpha>0
        expected+=(np.array(color,dtype=np.int32)-expected)*alpha[:,:,None]//128
    placement_error=np.abs(placed[:,:,:3].astype(np.int32)-expected)
    assert np.count_nonzero(coverage)>500, 'empty placement oracle'
    assert int(placement_error.max())<=2, ('wide placement pixels',int(placement_error.max()),int(np.count_nonzero(placement_error>2)))
    assert np.array_equal(placed[~coverage],wide[~coverage]), 'wide placement left old ink or escaped its owned rectangles'
    fallback=read('fallback',640,448)
    assert np.array_equal(fallback,read('fallback-placed',640,448)), \
        'refused scene fallback applied native wide placement'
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
            'canvas_single_projection':True,'wide_placement_pixels':int(np.count_nonzero(coverage)),
            'wide_placement_max_lsb':int(placement_error.max()),'wide_placement_scissor_guard':True,
            'wide_placement_canonical_unchanged':True,'fade_max_lsb':int(error.max())}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir',type=Path,required=True)
    parser.add_argument('--wgpu-library',type=Path,required=True)
    parser.add_argument('--compiler',default=os.environ.get('CXX','clang++'))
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
    sources += [G/(name+'.cpp') for name in ('hwdraw','hwstat','tiles','at1_hd_textures','authored_painter')]
    # Startup initializes the shipping authored painter. Link that owner and
    # its engine dependencies instead of replacing it with a success stub.
    sources += [R.parent/'engine'/(name+'.cpp') for name in (
        'wgpu_scene','material_pipeline','texture_resource_manager','wgpu_effect','scene_renderer',
        'wgpu_scene_playback','motion_presenter','scene_motion',
        'effect_wave','effect_projection','hse_geometry')]
    flags=[args.compiler,'-std=c++20','-DPS2_GPU','-O0','-ffp-contract=off','-ffunction-sections','-fdata-sections',
           *['-I'+str(p) for p in (R/'src',R/'include',R.parent/'engine/include',ROOT/'native',ROOT/'tests/vendor/wgpu-native/include')]]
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
    report={'scope':'Production raw GS geometry -> native GPU scene; source EE/VU visibility is outside this fixture',
            'status':'passed','pixel_readback':verify(obj),'output':proc.stdout+proc.stderr,
            'source_sha256':{str(p.relative_to(ROOT)):hashlib.sha256(p.read_bytes()).hexdigest()
                             for p in (G/'gpu.cpp',G/'hwdraw.cpp',G/'hwdraw.wgsl',G/'gs.wgsl',G/'window_ui.wgsl',
                                       G/'at1_hud_gpu.inc',ROOT/'native/at1_native_ui.hpp',
                                       ROOT/'native/at1_hud_canvas.hpp',ROOT/'native/at1_ui_canvas.hpp',
                                       ROOT/'native/at1_hud_packets.hpp',ROOT/'native/at1_hud_bridge.hpp',
                                       ROOT/'tests/native_widescreen_wgpu.cpp',Path(__file__),
                                       G/'authored_painter.cpp',*(p for p in sources if p.parent==R.parent/'engine'))}}
    (obj/'native-widescreen.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report,indent=2))


if __name__=='__main__':
    main()
