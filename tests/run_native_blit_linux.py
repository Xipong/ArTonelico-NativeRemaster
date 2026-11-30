#!/usr/bin/env python3
"""Offscreen production blit WGSL regression. Requires official wgpu-py + numpy.
Optional --names DIR consumes private 256x72 RGBA GS-alpha (0..128) captures.
No retail assets are bundled. This is not a live-game or texture-upload test.
"""
import argparse, hashlib, json, os, struct
from pathlib import Path
os.environ.setdefault('XDG_RUNTIME_DIR', '/tmp')
os.environ.setdefault('MESA_SHADER_CACHE_DIR', '/tmp/at1-mesa-cache')
import numpy as np
from hal_test_support import hal_wgpu as wgpu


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


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--names',type=Path);p.add_argument('--out',type=Path,default=Path('/tmp/at1-blit-test'));args=p.parse_args();args.out.mkdir(parents=True,exist_ok=True)
    source=Path(__file__).resolve().parents[1]/'upstream/runtime/runtime/src/gs/gpu/blit.wgsl'
    shader=source.read_text()
    # Exact pre-change algorithm reconstructed by removing only the new branch.
    start=shader.index('    if (all(footprint >=')
    end=shader.index('    let n = vec2<i32>',start)
    legacy=shader[:start]+shader[end:]
    adapter=wgpu.gpu.request_adapter_sync(power_preference='low-power')
    device=adapter.request_device_sync(required_limits={'max-storage-buffer-binding-size':128*1024*1024,'max-buffer-size':128*1024*1024})
    pipelines=[]
    for code in [shader,legacy]:
        module=device.create_shader_module(code=code)
        pipelines.append(device.create_render_pipeline(layout='auto',vertex={'module':module,'entry_point':'vs'},fragment={'module':module,'entry_point':'fs','targets':[{'format':'rgba8unorm'}]},primitive={'topology':'triangle-list'}))
    dummy=device.create_texture(size=(1,1,1),format='rgba8unorm',usage=wgpu.TextureUsage.TEXTURE_BINDING)
    def render(a,w,h,blend=0,old=False,scissor=None,texture=False):
        # A distinct previous field verifies that field addressing/blending survives.
        prev=a.copy();prev[:,:,:3]=255-prev[:,:,:3]
        storage=device.create_buffer_with_data(data=np.concatenate((a,prev)).tobytes(),usage=wgpu.BufferUsage.STORAGE)
        uniform=device.create_buffer_with_data(data=struct.pack('<8I',a.shape[1],a.shape[0],0,a.shape[0]*a.shape[1],blend,w,h,0x20000000 if texture else 0),usage=wgpu.BufferUsage.UNIFORM)
        native=dummy
        if texture:
            assert not blend
            native=device.create_texture(size=(a.shape[1],a.shape[0],1),format='rgba8unorm',usage=wgpu.TextureUsage.TEXTURE_BINDING|wgpu.TextureUsage.COPY_DST)
            device.queue.write_texture({'texture':native},a.tobytes(),{'bytes_per_row':a.shape[1]*4,'rows_per_image':a.shape[0]},(a.shape[1],a.shape[0],1))
        pipe=pipelines[int(old)]
        group=device.create_bind_group(layout=pipe.get_bind_group_layout(0),entries=[{'binding':0,'resource':{'buffer':storage}},{'binding':1,'resource':{'buffer':uniform}},{'binding':2,'resource':native.create_view()}])
        tex=device.create_texture(size=(w,h,1),format='rgba8unorm',usage=wgpu.TextureUsage.RENDER_ATTACHMENT|wgpu.TextureUsage.COPY_SRC)
        enc=device.create_command_encoder();rp=enc.begin_render_pass(color_attachments=[{'view':tex.create_view(),'resolve_target':None,'clear_value':(0,0,0,0),'load_op':'clear','store_op':'store'}]);rp.set_pipeline(pipe);rp.set_bind_group(0,group)
        if scissor: rp.set_scissor_rect(*scissor)
        rp.draw(3);rp.end();device.queue.submit([enc.finish()])
        raw=device.queue.read_texture({'texture':tex},{'bytes_per_row':w*4,'rows_per_image':h},(w,h,1))
        out=np.frombuffer(raw,np.uint8).reshape(h,w,4).copy();storage.destroy();uniform.destroy();tex.destroy()
        if texture: native.destroy()
        return out
    records=[]
    a=fixture(3840,2688,args.names)
    for w,h in [(2560,1440),(3840,2160)]:
        expected=oracle(a,w,h)
        for blend in [0,1]:
            got=render(a,w,h,blend)
            wanted=expected if not blend else np.full_like(expected,127.5)
            err=np.abs(got[:,:,:3].astype(float)-wanted)
            assert err.max()<=1.001,(w,h,blend,err.max())
            assert np.all(got[:,:,3]==255)
            records.append({'output':[w,h],'blend':blend,'max_error_lsb':float(err.max())})
            if blend==0:
                assert np.array_equal(got,render(a,w,h,texture=True)), 'direct native source differs from packed seal'
                old=render(a,w,h,old=True)
                olderr=np.abs(old[:,:,:3].astype(float)-wanted)
                assert olderr.max()>10
                records[-1]['legacy_max_error_lsb']=float(olderr.max())
                if w==3840:
                    assert np.all(got[20:70,50,:3]==255)
                    assert np.all(got[20:70,49,:3]==0)
                    assert np.any(old[20:70,49,:3]!=0), 'Legacy must blur unity-X bar'
                if w==2560 and args.names:
                    # Raw crop only: optional preview tools do not gate GPU correctness.
                    old[150:220,190:390].tofile(args.out/'qhd-name-before.rgba')
                    got[150:220,190:390].tofile(args.out/'qhd-name-after.rgba')
        print('PASS full frame',w,h,flush=True)
    # Exact 8:1 limit, odd integer edges, unchanged >8 and mixed-axis fallback.
    rng=np.random.default_rng(17)
    for sw,sh,w,h,area in [(64,56,8,7,True),(39,33,17,13,True),(81,79,8,7,False),(37,17,19,29,False)]:
        a=rng.integers(0,256,(sh,sw,4),dtype=np.uint8);a[:,:,3]=255
        got=render(a,w,h)
        assert np.array_equal(got,render(a,w,h,texture=True))
        if area: assert np.max(np.abs(got[:,:,:3]-oracle(a,w,h)))<=1.001
        else: assert np.array_equal(got,render(a,w,h,old=True))
        crop=render(a,w,h,scissor=(1,1,w-2,h-2));assert np.array_equal(crop[1:-1,1:-1],got[1:-1,1:-1]);assert np.all(crop[0]==0) and np.all(crop[-1]==0)
        records.append({'source':[sw,sh],'output':[w,h],'area':area,'scissor':'PASS'})
    report={'adapter':dict(adapter.info),'shader_sha256':hashlib.sha256(shader.encode()).hexdigest(),'legacy':'same production shader with new exact-area branch removed; not an independently fetched historic file','private_names':bool(args.names),'results':records,'native_texture':'all pixels equal to the packed source path for each unblended case','scope':'Offscreen full production vertex/fragment only; not live game'}
    (args.out/'report.json').write_text(json.dumps(report,indent=2));print(json.dumps(report,indent=2))
if __name__=='__main__':main()
