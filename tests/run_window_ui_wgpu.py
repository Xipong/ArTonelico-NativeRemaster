#!/usr/bin/env python3
"""Read back the complete shipping window UI shader with real C++ packet encoding.

The reference integrates original source cells in physical pixel footprints,
independently of the packed GPU ABI. No retail assets, live game or physical
GPU acceptance is implied. Missing dependencies/backend fail this command.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess

ROOT=Path(__file__).resolve().parents[1]
SHADER=ROOT/'upstream/runtime/runtime/src/gs/gpu/window_ui.wgsl'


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
    paths=[SHADER,ROOT/'native/at1_window_ui.hpp',ROOT/'native/at1_ui_coordinates.hpp',ROOT/'tests/window_ui_gpu_fixture.cpp',Path(__file__)]
    hashes={str(path.relative_to(ROOT)):hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}
    fixture=work/'window-ui-fixture'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O2','-I'+str(ROOT/'native'),str(ROOT/'tests/window_ui_gpu_fixture.cpp'),'-o',str(fixture)],check=True)
    adapter=wgpu.gpu.request_adapter_sync(power_preference='low-power')
    if adapter.info['backend_type']!=backends[args.backend]:raise RuntimeError('requested backend was not selected')
    device=adapter.request_device_sync()
    layout=device.create_bind_group_layout(entries=[
        {'binding':0,'visibility':wgpu.ShaderStage.VERTEX|wgpu.ShaderStage.FRAGMENT,'buffer':{'type':'uniform','min_binding_size':16}},
        {'binding':1,'visibility':wgpu.ShaderStage.VERTEX|wgpu.ShaderStage.FRAGMENT,'buffer':{'type':'read-only-storage'}},
        {'binding':2,'visibility':wgpu.ShaderStage.FRAGMENT,'buffer':{'type':'read-only-storage'}},
    ])
    pipeline_layout=device.create_pipeline_layout(bind_group_layouts=[layout])
    shader=SHADER.read_text()
    blend={'color':{'src_factor':'src-alpha','dst_factor':'one-minus-src-alpha','operation':'add'},
           'alpha':{'src_factor':'one','dst_factor':'one-minus-src-alpha','operation':'add'}}
    pipelines={}
    def pipeline(code,fmt):
        key=(code,fmt)
        if key not in pipelines:
            module=device.create_shader_module(code=code)
            pipelines[key]=device.create_render_pipeline(layout=pipeline_layout,
                vertex={'module':module,'entry_point':'vs'},fragment={'module':module,'entry_point':'fs','targets':[{'format':fmt,'blend':blend}]},
                primitive={'topology':'triangle-list','cull_mode':'none'})
        return pipelines[key]
    def render(code,fmt,width,height,canvas):
        values=[np.array([width,height,*canvas['logical']],np.float32).tobytes(),(work/'draws.bin').read_bytes(),(work/'atlas.bin').read_bytes()]
        buffers=[device.create_buffer_with_data(data=data,usage=wgpu.BufferUsage.UNIFORM if i==0 else wgpu.BufferUsage.STORAGE) for i,data in enumerate(values)]
        group=device.create_bind_group(layout=layout,entries=[{'binding':i,'resource':{'buffer':buffer}} for i,buffer in enumerate(buffers)])
        target=device.create_texture(size=(width,height,1),format=fmt,usage=wgpu.TextureUsage.RENDER_ATTACHMENT|wgpu.TextureUsage.COPY_SRC)
        encoder=device.create_command_encoder()
        renderpass=encoder.begin_render_pass(color_attachments=[{'view':target.create_view(),'load_op':'clear','store_op':'store','clear_value':(0,0,0,0)}])
        renderpass.set_pipeline(pipeline(code,fmt));renderpass.set_bind_group(0,group)
        renderpass.draw(6,len(values[1])//48);renderpass.end();device.queue.submit([encoder.finish()])
        data=device.queue.read_texture({'texture':target},{'bytes_per_row':width*4,'rows_per_image':height},(width,height,1))
        result=np.frombuffer(data,np.uint8).reshape(height,width,4).copy()
        if fmt=='bgra8unorm':result=result[...,[2,1,0,3]]
        target.destroy()
        for buffer in buffers:buffer.destroy()
        return result
    report={'scope':'shipping full-window WGSL + actual C++ Packet encoder; source-cell coverage/nearest oracle, no game acceptance',
            'adapter':dict(adapter.info),'wgpu_python':wgpu.__version__,'graphics':'direct-wgpu-hal','c_abi':list(lib_version_info),'source_sha256':hashes,'cases':[]}
    # Both surface formats, full window/aspect changes, high DPI and fractional
    # display scale. The 4K page still uses its owned24/96 source glyphs directly.
    cases=[(1280,720,1280,720),(1920,1080,1920,1080),(2560,1440,1280,720),
           (3840,2160,1920,1080),(1440,1080,1440,1080),(1921,1081,1281,721)]
    for width,height,cw,ch in cases:
        subprocess.run([str(fixture),str(work),str(width),str(height),str(cw),str(ch)],check=True,capture_output=True,text=True)
        canvas=json.loads((work/'reference.json').read_text());want=reference(canvas,width,height)
        for fmt in ['rgba8unorm','bgra8unorm']:
            got=render(shader,fmt,width,height,canvas)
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
    mutations={
        'source640x448':shader.replace('surface.logical','vec2<f32>(640.0,448.0)'),
        'rounded-logical-origin':re.sub(r'let d=(draws\[[^]]+\]);',r'var d=\1; d.bounds=floor(d.bounds);',shader),
        'ignored-image-uv':shader.replace('let source_scale=(d.uv.zw-d.uv.xy)/(d.bounds.zw-d.bounds.xy);','let source_scale=size/(d.bounds.zw-d.bounds.xy);').replace('+d.uv.xy','+vec2<f32>(0.0)'),
    }
    report['negative_controls']=[]
    for name,code in mutations.items():
        if code==shader:raise RuntimeError('negative control did not change the shader: '+name)
        got=render(code,'rgba8unorm',width,height,canvas)
        count=int(np.count_nonzero(np.max(np.abs(got.astype(np.int16)-want.astype(np.int16)),axis=2)>2))
        if count==0:raise AssertionError('undetected regression: '+name)
        report['negative_controls'].append({'mutation':name,'mismatch_pixels':count});print(f'PASS rejected {name}: {count} mismatching pixels',flush=True)
    if hashes!={str(path.relative_to(ROOT)):hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}:
        raise RuntimeError('source changed during acceptance')
    report['cases_passed']=len(report['cases']);report['pixels_checked']=sum(c['pixels'] for c in report['cases'])
    (work/'report.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report,indent=2))


if __name__=='__main__':main()
