#!/usr/bin/env python3
"""Linux only: owned sprite lists/images against normal GS draw calls and the production painter.
No retail inputs, PLAYER hook or window. Run in agent-storage; see report and lossless 1:1 motion pair.
"""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import subprocess
from statistics import median

import numpy as np
from PIL import Image, ImageDraw
from run_pc_scene_wgpu import painter_sources, G, R, ROOT


def build(obj):
    sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT', '/home/xipong/agent-work-main/toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
    lib = (sdk/'lib/libwgpu_native.so').resolve(strict=True)
    engine = R.parent/'engine'
    sources = [ROOT/'tests/scene_sprite_list_wgpu.cpp', *painter_sources(obj)[1:], G/'authored_painter.cpp',
               *(engine/name for name in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp', 'wgpu_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp'))]
    cxx = os.environ.get('CXX','clang++')
    flags = ['-std=c++20', '-O1', '-ffp-contract=off', '-DPS2_GPU', '-ffunction-sections', '-fdata-sections', '-pthread',
             *['-I'+str(p) for p in (R/'src',R/'include',ROOT/'native',engine/'include',sdk/'include')]]
    def compile_one(src):
        target = obj/(src.name+'.o'); subprocess.run([cxx,*flags,'-c',src,'-o',target],check=True); return target
    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one,sources))
    binary = obj/'effect-consumer'
    wraps = ['CommandEncoderBeginRenderPass','CommandEncoderBeginComputePass','RenderPassEncoderDraw','QueueSubmitForIndex']
    subprocess.run([cxx,*objects,*['-Wl,--wrap=wgpu'+w for w in wraps],'-Wl,--gc-sections','-pthread',str(lib),'-Wl,-rpath,'+str(lib.parent),'-o',binary],check=True)
    return binary


def main():
    obj,out=map(lambda k:Path(os.environ[k]),('AGENT_OBJ_DIR','AGENT_OUT_DIR'))
    binary=build(obj)
    env={k:v for k,v in os.environ.items() if not k.startswith(('PS2_','PROBE_'))}
    env.update(XDG_RUNTIME_DIR=str(obj),XDG_CACHE_HOME=str(obj/'cache'),PS2_GPU_BACKEND='vulkan',PS2_GPU_FALLBACK='1',PS2_TILE_THREAD='0',PS2_GPU_SUBMIT_THREAD='0')
    report={'scope':'Two synthetic moving sprite lists; actual GS reference, not an AT1 game capture. Wall time includes recording, submit and GPU completion on software Vulkan; no pacing claim.', 'profiles':[]}
    stats={}
    for name,control in [('gs',''),('native',''),('reverse','PROBE_REVERSE'),('stale','PROBE_STALE')]:
        path=obj/name;path.mkdir()
        p=subprocess.run([binary,path,'gs' if name=='gs' else 'native'],env={**env,**({control:'1'} if control else {})},capture_output=True,text=True,timeout=150)
        if p.returncode or 'Validation Error' in p.stderr: raise RuntimeError(f'{name}: {p.stdout}\n{p.stderr}')
        report['adapter']=next(s[8:] for s in p.stdout.splitlines() if s.startswith('adapter '))
        for l in p.stdout.splitlines():
            if l.startswith('row '):
                _,profile,frame,*vals=l.split();stats[name,int(profile),int(frame)]=[*(int(v) for v in vals[:-1]),float(vals[-1])]
    def image(name,profile,frame,stage):return np.fromfile(obj/name/f'{profile}-{frame}-{stage}.rgba',np.uint8).reshape(64,128,4)
    def diff(a,b):return int(np.any(a!=b,axis=-1).sum())
    canvases=[Image.new('RGB',(256,160),(20,20,20)) for _ in range(4)]
    for i,canvas in enumerate(canvases):
        d=ImageDraw.Draw(canvas);d.text((2,0),'GS reference',fill='white');d.text((130,0),'Native list',fill='white')
    for profile in (0,1):
        row={'stream':['overlapping trail','two sources + external read'][profile],'frames':[],'counts':{},'warm_wall_ms_median':{},'warm_samples':16}
        for leg in ('gs','native'):
            rows=[stats[leg,profile,f] for f in range(4,20)]
            assert all(r[:-1]==rows[0][:-1] for r in rows)
            row['counts'][leg]=dict(zip(('shapes_with_clear','logical_lists_with_clear','queue_submits','compute_passes','render_passes','draw_calls','gs_rasters'),rows[0][:-1],strict=True))
            row['warm_wall_ms_median'][leg]=median(r[-1] for r in rows)
        nc=row['counts']['native']; assert nc['gs_rasters']==0 and nc['queue_submits']==profile+1 and nc['render_passes']==nc['draw_calls']==profile+2, nc
        assert row['counts']['gs']['gs_rasters'] and not row['counts']['gs']['draw_calls']
        for f in range(4):
            for s in range(profile+1):
                ref,actual,rev,stale=[image(k,profile,f,s) for k in ('gs','native','reverse','stale')]
                assert diff(rev,actual)>0, 'transparent overlaps must be order-sensitive'
                assert (diff(stale,actual)>0)==(s==1), 'later source influenced wrong checkpoint'
                assert diff(actual,np.array([12,24,48,0]))>100 and diff(ref,np.array([12,24,48,0]))>100
                # Report visible RGB differences, not a per-channel art admission threshold.
                err=np.abs(actual[...,:3].astype(int)-ref[...,:3])
                assert float(err.mean()) < 2, 'hardware list lost the reference color/coverage'
                row['frames'].append(dict(frame=f,stage=s,rgb_diff_pixels=diff(ref[...,:3],actual[...,:3]),max_lsb=int(err.max()),mean_abs_lsb=float(err.mean()),order_control_pixels=diff(rev,actual),source_control_pixels=diff(stale,actual)))
                if s==profile:
                    for x,im in ((0,ref),(128,actual)):canvases[f].paste(Image.fromarray(im[...,:3]),(x,16+profile*72))
            if profile:
                assert diff(image('native',1,f,0),image('native',1,f,1))>0, 'external reader got final target instead of prefix'
        assert len({image('native',profile,f,profile).tobytes() for f in range(4)})==4
        report['profiles'].append(row)
    canvases[0].save(out/'sprite-motion.png',save_all=True,append_images=canvases[1:],duration=180,loop=0)
    (out/'sprite-list.json').write_text(json.dumps(report,indent=2)+'\n')
    for p in report['profiles']:print(p['stream'],p['counts'],p['warm_wall_ms_median'],p['frames'][0],flush=True)


if __name__=='__main__':main()
