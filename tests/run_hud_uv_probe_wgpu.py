#!/usr/bin/env python3
"""Production GS shade_at UV witness for the modern original-HUD adapter.

Only plot's terminal call is redirected to capture interpolated UV. The full
shipping shader is parsed and shade_at's geometry/selection arithmetic executes
unchanged. This is a sampling-boundary witness, not a VRAM/raster/game gate.
"""
from pathlib import Path
import argparse
import hashlib
import json
import os
import shlex
import subprocess

ROOT=Path(__file__).resolve().parents[1]
GPU=ROOT/'upstream/runtime/runtime/src/gs/gpu'
WRAPPER=r'''
var<private> hud_probe_index: u32;
fn hud_probe_capture(s: Setup,x: i32,y: i32,k: u32,at: Attr) {
    scratch[hud_probe_index*3u]=bitcast<u32>(at.s/16.0);
    scratch[hud_probe_index*3u+1u]=bitcast<u32>(at.t/16.0);
    scratch[hud_probe_index*3u+2u]=1u;
}
@compute @workgroup_size(64)
fn hud_probe(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i=gid.x;
    if(i>=arrayLength(&scratch)/3u){return;}
    let p=i*32u;
    var s: Setup;
    s.flags=F_TME|F_FST;s.tpsm=0u;s.dec=0xffffffffu;s.mip=0u;
    s.hd=select(0xffffffffu,0u,data[p+31u]!=0u);
    let x=i32(data[p+28u]);let y=i32(data[p+29u]);let k=data[p+30u];
    let px=f32(x)+f32(k%SCALE)/f32(SCALE);
    let py=f32(y)+f32(k/SCALE)/f32(SCALE);
    hud_probe_index=i;
    shade_at(p,s,x,y,k,px,py);
}
'''

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--work-dir',type=Path,required=True)
    p.add_argument('--backend',choices=['vulkan','gl','dx12','metal'],default='vulkan')
    args=p.parse_args();work=args.work_dir.resolve();work.mkdir(parents=True,exist_ok=True)
    names={'vulkan':'Vulkan','gl':'OpenGL','dx12':'D3D12','metal':'Metal'}
    os.environ['WGPU_BACKEND_TYPE']=names[args.backend]
    import numpy as np
    import wgpu
    from wgpu.backends.wgpu_native._ffi import lib_version_info
    pin=ROOT/'tests/vendor/wgpu-native/manifest.json'
    expected_version=tuple(int(n) for n in json.loads(pin.read_text())['wgpu_native']['tag'].removeprefix('v').split('.'))
    if tuple(lib_version_info)!=expected_version:raise RuntimeError('wgpu-native SDK differs from production pin')
    source=(GPU/'gs.wgsl').read_text()
    boundary='    plot(s, x, y, k, at);'
    if source.count(boundary)!=1:raise RuntimeError('production plot boundary changed; inspect sampling contract')
    captured=source.replace(boundary,'    hud_probe_capture(s, x, y, k, at);')+WRAPPER
    paths=[GPU/'gs.wgsl',ROOT/'native/at1_hud_canvas.hpp',ROOT/'native/at1_ui_canvas.hpp',
           ROOT/'tests/hud_uv_probe.cpp',Path(__file__)]
    hashes={str(path.relative_to(ROOT)):hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}
    executable=work/'hud-uv-probe'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O2',
        '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
        str(ROOT/'tests/hud_uv_probe.cpp'),'-o',str(executable)],check=True)
    adapter=wgpu.gpu.request_adapter_sync(power_preference='low-power')
    if adapter.info['backend_type']!=names[args.backend]:raise RuntimeError('requested backend unavailable')
    device=adapter.request_device_sync();module=device.create_shader_module(code=captured)
    report={'scope':__doc__,'adapter':dict(adapter.info),'wgpu_native':list(lib_version_info),'source_sha256':hashes,'cases':[]}
    for scale in [1,2,3,4,6]:
        subprocess.run([str(executable),str(work),str(scale)],check=True,capture_output=True,text=True)
        expected=np.fromfile(work/'expected.bin',np.float64).reshape(-1,2)
        data=device.create_buffer_with_data(data=(work/'records.bin').read_bytes(),usage=wgpu.BufferUsage.STORAGE)
        scratch=device.create_buffer(size=len(expected)*12,usage=wgpu.BufferUsage.STORAGE|wgpu.BufferUsage.COPY_SRC)
        pipeline=device.create_compute_pipeline(layout='auto',compute={'module':module,'entry_point':'hud_probe',
            'constants':{'SCALE':scale,'HAS_HD':True,'HAS_MIP':False,'HAS_EXACT_RT':False,'EXPLICIT_FMA':False}})
        group=device.create_bind_group(layout=pipeline.get_bind_group_layout(0),entries=[
            {'binding':3,'resource':{'buffer':data}},{'binding':5,'resource':{'buffer':scratch}}])
        encoder=device.create_command_encoder();compute=encoder.begin_compute_pass()
        compute.set_pipeline(pipeline);compute.set_bind_group(0,group);compute.dispatch_workgroups((len(expected)+63)//64)
        compute.end();device.queue.submit([encoder.finish()])
        raw=np.frombuffer(device.queue.read_buffer(scratch),np.uint32).reshape(-1,3)
        if not np.all(raw[:,2]==1):raise AssertionError('production GS source coverage unexpectedly rejected a probe')
        actual=raw[:,:2].copy().view(np.float32)
        error=np.abs(actual-expected)
        if np.max(error)>1e-4:raise AssertionError((scale,float(error.max())))
        report['cases'].append({'scale':scale,'source_path':'native integer sample' if scale==1 else 'HD fine sample',
            'uv_pairs':len(expected),'max_uv_error_texels':float(error.max())})
        print(f'PASS production shade_at scale{scale}: {len(expected)} UV pairs, max error {error.max():.9g}',flush=True)
        data.destroy();scratch.destroy()
    if hashes!={str(path.relative_to(ROOT)):hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}:
        raise RuntimeError('source changed during sampling acceptance')
    report['uv_pairs_checked']=sum(c['uv_pairs'] for c in report['cases'])
    (work/'report.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))

if __name__=='__main__':main()
