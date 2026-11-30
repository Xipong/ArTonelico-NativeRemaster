#!/usr/bin/env python3
"""Read back shipping HUD WGSL anchors, image flags and final-aperture clipping.

Uses the real C++ encoder and fitted-instance ABI. The oracle projects original
source cells into the fitted rectangle without decoding GPU records. Software
backend validation does not imply Windows, hardware GPU or live-game acceptance.
Missing dependencies/backend fail this standalone command.
"""
from __future__ import annotations
import argparse
import copy
import hashlib
import json
import os
from pathlib import Path
import shlex
import struct
import subprocess

from run_window_ui_wgpu import reference

ROOT=Path(__file__).resolve().parents[1]
SHADER=ROOT/'upstream/runtime/runtime/src/gs/gpu/window_ui.wgsl'


def fitted_reference(canvas,width,height,fit):
    """Original source coordinates -> physical fitted picture, then scissor."""
    x,y,w,h=fit
    projected=copy.deepcopy(canvas)
    projected['logical']=[width,height]
    for draw in projected['draws']:
        anchor={'left':0,'center':.5,'right':1}[draw['anchor']]
        ox,oy=draw['offset'];left,top,right,bottom=draw['source_bounds']
        origin=x+anchor*(w-1440*h/1080)
        draw['bounds']=[origin+(left*2.25+ox)*h/1080,y+top*h/448+oy*h/1080,
                        origin+(right*2.25+ox)*h/1080,y+bottom*h/448+oy*h/1080]
    result=reference(projected,width,height)
    result[:y]=0;result[y+h:]=0;result[:,:x]=0;result[:,x+w:]=0
    return result


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir',type=Path,required=True)
    parser.add_argument('--backend',choices=['vulkan','gl','dx12','metal'],default='vulkan')
    args=parser.parse_args();work=args.work_dir.resolve();work.mkdir(parents=True,exist_ok=True)
    backends={'vulkan':'Vulkan','gl':'OpenGL','dx12':'D3D12','metal':'Metal'}
    os.environ['WGPU_BACKEND_TYPE']=backends[args.backend]
    import numpy as np
    from hal_test_support import load_hal_wgpu
    wgpu = load_hal_wgpu()
    from wgpu.backends.wgpu_native._ffi import lib_version_info
    pin=ROOT/'third_party/webgpu-headers/manifest.json'
    expected=tuple(int(part) for part in json.loads(pin.read_text())['wgpu_native']['tag'].removeprefix('v').split('.'))
    if tuple(lib_version_info)!=expected:raise RuntimeError('Python descriptors differ from production C ABI')
    paths=[SHADER,ROOT/'native/at1_window_ui.hpp',ROOT/'native/at1_hud_layout.hpp',
           ROOT/'native/at1_ui_layout_data.hpp',ROOT/'native/at1_ui_coordinates.hpp',
           ROOT/'tests/hud_layout_gpu_fixture.cpp',ROOT/'tests/run_window_ui_wgpu.py',Path(__file__),pin]
    def hashes():return {str(path.relative_to(ROOT)):hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}
    sources=hashes();fixture=work/'hud-layout-fixture'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O2','-Wall','-Wextra','-Werror',
                    '-I'+str(ROOT/'native'),str(ROOT/'tests/hud_layout_gpu_fixture.cpp'),'-o',str(fixture)],check=True)
    adapter=wgpu.gpu.request_adapter_sync(power_preference='low-power')
    if adapter.info['backend_type']!=backends[args.backend]:raise RuntimeError('requested backend was not selected')
    device=adapter.request_device_sync()
    layout=device.create_bind_group_layout(entries=[
        {'binding':0,'visibility':wgpu.ShaderStage.VERTEX|wgpu.ShaderStage.FRAGMENT,'buffer':{'type':'uniform','min_binding_size':16}},
        {'binding':1,'visibility':wgpu.ShaderStage.VERTEX|wgpu.ShaderStage.FRAGMENT,'buffer':{'type':'read-only-storage'}},
        {'binding':2,'visibility':wgpu.ShaderStage.FRAGMENT,'buffer':{'type':'read-only-storage'}},
    ])
    pipeline_layout=device.create_pipeline_layout(bind_group_layouts=[layout])
    shader=SHADER.read_text();pipelines={}
    blend={'color':{'src_factor':'src-alpha','dst_factor':'one-minus-src-alpha','operation':'add'},
           'alpha':{'src_factor':'one','dst_factor':'one-minus-src-alpha','operation':'add'}}
    def pipeline(code,fmt):
        key=(code,fmt)
        if key not in pipelines:
            module=device.create_shader_module(code=code)
            pipelines[key]=device.create_render_pipeline(layout=pipeline_layout,
                vertex={'module':module,'entry_point':'vs'},fragment={'module':module,'entry_point':'fs','targets':[{'format':fmt,'blend':blend}]},
                primitive={'topology':'triangle-list','cull_mode':'none'})
        return pipelines[key]
    def render(code,fmt,width,height,fit,canvas,draw_bytes=None):
        values=[np.array([width,height,*canvas['logical']],np.float32).tobytes(),
                (work/'draws.bin').read_bytes() if draw_bytes is None else draw_bytes,(work/'atlas.bin').read_bytes()]
        if len(values[1])!=48*len(canvas['draws']):raise AssertionError('C++ Draw ABI changed')
        buffers=[device.create_buffer_with_data(data=data,usage=wgpu.BufferUsage.UNIFORM if i==0 else wgpu.BufferUsage.STORAGE) for i,data in enumerate(values)]
        group=device.create_bind_group(layout=layout,entries=[{'binding':i,'resource':{'buffer':buffer}} for i,buffer in enumerate(buffers)])
        target=device.create_texture(size=(width,height,1),format=fmt,usage=wgpu.TextureUsage.RENDER_ATTACHMENT|wgpu.TextureUsage.COPY_SRC)
        encoder=device.create_command_encoder()
        renderpass=encoder.begin_render_pass(color_attachments=[{'view':target.create_view(),'load_op':'clear','store_op':'store','clear_value':(0,0,0,0)}])
        renderpass.set_pipeline(pipeline(code,fmt));renderpass.set_bind_group(0,group)
        renderpass.set_viewport(0,0,width,height,0,1);renderpass.set_scissor_rect(*fit)
        renderpass.draw(6,len(canvas['draws']),0,canvas['first_instance'])
        renderpass.end();device.queue.submit([encoder.finish()])
        data=device.queue.read_texture({'texture':target},{'bytes_per_row':width*4,'rows_per_image':height},(width,height,1))
        result=np.frombuffer(data,np.uint8).reshape(height,width,4).copy()
        if fmt=='bgra8unorm':result=result[...,[2,1,0,3]]
        target.destroy()
        for buffer in buffers:buffer.destroy()
        return result
    def prepare(width,height,fit,mode):
        subprocess.run([str(fixture),str(work),str(width),str(height),*(str(v) for v in fit),mode],check=True,capture_output=True,text=True)
        return json.loads((work/'reference.json').read_text())
    def difference(got,want):
        error=np.abs(got.astype(np.int16)-want.astype(np.int16))
        return error,np.max(error,axis=2)>2
    report={'scope':'full shipping WGSL + actual C++ HUD encoding/fitted instances; independent original-cell oracle',
            'limitations':'no Windows, physical GPU or live-game acceptance',
            'adapter':dict(adapter.info),'wgpu_python':wgpu.__version__,'graphics':'direct-wgpu-hal','c_abi':list(lib_version_info),
            'source_sha256':sources,'cases':[],'negative_controls':[]}
    cases=[(320,240,(0,30,320,180),'anchors'),(480,300,(0,15,480,270),'anchors'),
           (640,360,(0,0,640,360),'anchors'),(481,301,(0,15,481,270),'anchors'),
           (640,360,(80,0,479,360),'anchors'),
           (320,240,(0,30,320,180),'prefit-negative'),(480,300,(0,15,480,270),'prefit-negative'),
           (320,240,(0,30,320,180),'offscreen'),(640,360,(0,0,640,360),'offscreen')]
    for width,height,fit,mode in cases:
        canvas=prepare(width,height,fit,mode);want=fitted_reference(canvas,width,height,fit)
        if mode=='offscreen':assert not np.any(want),'offscreen fixture is visible'
        else:assert np.any(want),'visible fixture is empty'
        if mode=='prefit-negative':assert all(d['bounds'][0]<0 for d in canvas['draws'])
        for fmt in ('rgba8unorm','bgra8unorm'):
            got=render(shader,fmt,width,height,fit,canvas);error,bad=difference(got,want)
            if np.any(bad):
                yy,xx=np.nonzero(bad)
                details=[{'xy':[int(x),int(y)],'actual':got[y,x].tolist(),'expected':want[y,x].tolist()} for x,y in zip(xx[:12],yy[:12])]
                raise AssertionError((width,height,fit,mode,fmt,int(error.max()),int(bad.sum()),details))
            report['cases'].append(dict(drawable=[width,height],fit=list(fit),mode=mode,format=fmt,
                                       pixels=width*height,max_rgba_error=int(error.max()),mismatch_pixels=int(bad.sum())))
            print(f'PASS {width}x{height} {mode} {fmt}: max error {error.max()}',flush=True)
    width,height,fit=480,300,(0,15,480,270)
    canvas=prepare(width,height,fit,'anchors');want=fitted_reference(canvas,width,height,fit)
    mutations={'ignored-anchor':shader.replace('let anchor=1.0-0.5*f32((side>>28u)&3u);','let anchor=1.0;'),
               'legacy-width-mask':shader.replace('d.side&0x0fffffffu','d.side&0x3fffffffu')}
    for name,code in mutations.items():
        if code==shader:raise AssertionError('negative-control mutation no longer matches: '+name)
        got=render(code,'rgba8unorm',width,height,fit,canvas);_,bad=difference(got,want)
        count=int(bad.sum())
        if count==0:raise AssertionError('undetected regression: '+name)
        report['negative_controls'].append(dict(mutation=name,mismatch_pixels=count))
        print(f'PASS rejected {name}: {count} pixels',flush=True)
    # Reproduce the old early full-window clip, including its UV crop, using
    # isolated encoded bytes. Original C++ packets and shipping shader stay intact.
    canvas=prepare(width,height,fit,'prefit-negative');want=fitted_reference(canvas,width,height,fit)
    early=bytearray((work/'draws.bin').read_bytes())
    for start in range(0,len(early),48):
        left,_,right,_=struct.unpack_from('<4f',early,start)
        u0,_,u1,_=struct.unpack_from('<4f',early,start+32)
        struct.pack_into('<f',early,start,0)
        struct.pack_into('<f',early,start+32,u0+(u1-u0)*(-left)/(right-left))
    _,bad=difference(render(shader,'rgba8unorm',width,height,fit,canvas,early),want)
    if not np.any(bad):raise AssertionError('undetected regression: early-window-clip')
    report['negative_controls'].append(dict(mutation='early-window-clip',mismatch_pixels=int(bad.sum())))
    print(f'PASS rejected early-window-clip: {bad.sum()} pixels',flush=True)
    if hashes()!=sources:raise RuntimeError('source changed during acceptance')
    report['cases_passed']=len(report['cases']);report['pixels_checked']=sum(c['pixels'] for c in report['cases'])
    (work/'report.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(dict(cases_passed=report['cases_passed'],pixels_checked=report['pixels_checked'],
                          adapter=report['adapter'],report=str(work/'report.json')),indent=2))


if __name__=='__main__':main()
