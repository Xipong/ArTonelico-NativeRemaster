#!/usr/bin/env python3
"""Diagnostic of production nearest sampler coordinates, not a raster/game gate.
Requires wgpu-py and numpy. No retail assets. Prints a JSON evidence report.
"""
from pathlib import Path
import os,json
os.environ['XDG_RUNTIME_DIR']='/tmp';os.environ['MESA_SHADER_CACHE_DIR']='/tmp/at1-mesa-cache'
import wgpu,numpy as np
source=(Path(__file__).resolve().parents[1]/'upstream/runtime/runtime/src/gs/gpu/gs.wgsl').read_text()
# Storage addressing uses a linear test table, deliberately not a GS swizzle proof.
wrapper='''
@compute @workgroup_size(1)
fn witness() {
 var s: Setup;
 s.tf=Fmt(0u,1u,0u,86u,0xffffffffu);
 s.tw=6u;s.th=5u;s.dec=0xffffffffu;s.hd=0xffffffffu;s.tpsm=0u;
 s.flags=F_TME;
 upscaled_source=true;
 for(var y=0u;y<32u;y+=1u) { for(var x=0u;x<64u;x+=1u) {
  for(var k=0u;k<SCALE*SCALE;k+=1u) {
   atomicStore(&vram[(y*64u+x)*SCALE*SCALE+k], 0x80000000u | ((x*SCALE+k%SCALE)&255u) | (((y*SCALE+k/SCALE)&255u)<<8u));
  }
 } }
 for(var i=0u;i<64u;i+=1u) {
  let k=i%(SCALE*SCALE);
  let u=4.0+f32(i)*0.125;
  let v=3.0+f32(i)*0.0625;
  scratch[2u*i]=sample(s,u,v,k);
  scratch[2u*i+1u]=tap_upscaled(s,i32(floor(u*f32(SCALE))),i32(floor(v*f32(SCALE))));
 }
}
'''
a=wgpu.gpu.request_adapter_sync(power_preference='low-power');d=a.request_device_sync();m=d.create_shader_module(code=source+wrapper)
results=[]
for scale in range(1,7):
 p=d.create_compute_pipeline(layout='auto',compute={'module':m,'entry_point':'witness','constants':{'SCALE':scale}})
 vals={0:np.zeros(2048*scale*scale,np.uint32),1:np.arange(2048,dtype=np.uint32)*4,3:np.zeros(64,np.uint32),4:np.zeros(512,np.uint32),5:np.zeros(128,np.uint32),7:np.zeros(1,np.uint32)}
 # Reflection retains only actual reachable bindings.
 bs={i:d.create_buffer_with_data(data=v,usage=wgpu.BufferUsage.STORAGE|wgpu.BufferUsage.COPY_SRC) for i,v in vals.items()}
 g=d.create_bind_group(layout=p.get_bind_group_layout(0),entries=[{'binding':i,'resource':{'buffer':b}} for i,b in bs.items()])
 e=d.create_command_encoder();c=e.begin_compute_pass();c.set_pipeline(p);c.set_bind_group(0,g);c.dispatch_workgroups(1);c.end();d.queue.submit([e.finish()])
 out=np.frombuffer(d.queue.read_buffer(bs[5]),np.uint32).reshape(-1,2)
 i=np.arange(64,dtype=np.uint32);k=i%(scale*scale)
 # Independent integer CPU coordinates for u=4+i/8, v=3+i/16.
 want=0x80000000|((4*scale+i*scale//8)&255)|(((3*scale+i*scale//16)&255)<<8)
 assert np.array_equal(out[:,1],want), 'inner-grid reference disagrees with CPU'
 legacy=0x80000000|(((4+i//8)*scale+k%scale)&255)|((((3+i//16)*scale+k//scale)&255)<<8)
 assert np.array_equal(out[:,0],legacy), 'production nearest semantics changed; investigate'
 bad=int(np.sum(out[:,0]!=out[:,1]));results.append({'scale':scale,'mismatches':bad});assert (bad==0)==(scale==1)
print(json.dumps({'adapter':dict(a.info),'scope':'production sample/tap_upscaled helper witness; synthetic linear address table, not raster or game proof','results':results},indent=2))
