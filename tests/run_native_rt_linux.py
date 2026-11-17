#!/usr/bin/env python3
"""Exact nearest render-target experiment witness. Needs g++, wgpu-py, NumPy.
Runs production raster with actual GS swizzle tables and host-admitted rational
coefficients. Synthetic sprite/texture; no game assets or gameplay acceptance.
"""
import os
os.environ['XDG_RUNTIME_DIR']='/tmp';os.environ['MESA_SHADER_CACHE_DIR']='/tmp/at1-mesa-cache'
from pathlib import Path
import wgpu,numpy as np
import argparse, subprocess, json
from test_gpu_present_ack import scope
ROOT=Path(__file__).resolve().parents[1]
RUNTIME=ROOT/'upstream/runtime/runtime'
parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--work-dir',type=Path,required=True)
args=parser.parse_args();work=args.work_dir.resolve();work.mkdir(parents=True,exist_ok=True)
gpu=(RUNTIME/'src/gs/gpu/gpu.cpp').read_text();start=gpu.index('namespace native_rt_nearest {')
(work/'rt_axis.inc').write_text('#include <cstdint>\n#include <numeric>\n#include <initializer_list>\n'+gpu[start:gpu.index('// end native_rt_nearest',start)])
gs=(RUNTIME/'src/gs/gs.cpp').read_text();start=gs.index('std::uint32_t g_off32[')
mem='#include "gs/gs.hpp"\n#include <algorithm>\n#include <cstring>\nnamespace ps2::gs {\nalignas(64) std::uint8_t g_memory[kMemorySize];\n'
mem+=gs[start:gs.index('void raise(std::uint32_t bit)',start)]
for signature in ('void swizzle_tables(', 'std::uint32_t address32('):mem+=scope(gs,signature)+'\n'
(work/'native_ui_memory.inc').write_text(mem+'}\n')
binary=work/'cpu'
subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(work),'-I'+str(RUNTIME/'include'),'-I'+str(RUNTIME/'src'),str(ROOT/'tests/native_rt_nearest_cpu.cpp'),'-o',str(binary)],check=True)
subprocess.run([str(binary),str(work)],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
src=(RUNTIME/'src/gs/gpu/gs.wgsl').read_text()
results=[]
baselines={}
a=wgpu.gpu.request_adapter_sync(power_preference='low-power');d=a.request_device_sync()
f=lambda x:np.float32(x).view(np.uint32)
tables=np.fromfile(work/'tables.bin',np.uint32)
addresses=np.fromfile(work/'addresses.bin',np.uint32).reshape(32,64)
coeff=np.fromfile(work/'coeff.bin',np.int32).reshape(6,4).view(np.uint32)
for scale in [1,2,3,4,5,6]:
 for variant in ['supported','ct24-source','ct24-target','bilinear','stq']:
  for native in [False,True]:
   shader=src
   m=d.create_shader_module(code=shader)
   data=np.zeros(4096,np.uint32);prm=np.zeros(64,np.uint32)
   # Every sample of the 16x16 destination rectangle is visited by real raster.
   nt=scale*scale
   for ty in range(scale):
    for tx in range(scale):
     j=ty*scale+tx;data[2*j]=tx|(ty<<16);data[2*j+1]=j
   data[2*nt+1]=nt
   prim=128;setup=192;lists=256
   data[lists:lists+(nt+1)//2]=0
   data[prim+1]=1|(0x200 if native and scale>1 else 0);data[prim+3]=15|(15<<16)
   data[prim+4:prim+8]=[f(0),f(0),f(16),f(16)]
   data[prim+12:prim+14]=0x80808080
   data[prim+15:prim+21]=[f(8),f(8),f(1),f(136),f(136),f(1)]
   if native and scale>1:
    data[prim+8],data[prim+9],data[prim+10],data[prim+14]=coeff[scale-1]
    data[prim+21],data[prim+22],data[prim+23],data[prim+25]=coeff[scale-1]
   data[setup]=2|16|32|8192;data[setup+2]=1;data[setup+7]=1<<20
   data[setup+10]=15<<16;data[setup+11]=15<<16
   data[setup+13]=1;data[setup+15]=6|(5<<8);data[setup+24]=0xffffffff
   data[setup+25:setup+30]=[0,1,0,86,0xffffffff]
   data[setup+30:setup+35]=[8192,1,0,86,0xffffffff]
   data[setup+35:setup+40]=[16384,1,0,86,0xffffffff]
   if variant=='ct24-source':data[setup+14]=1;data[setup+29]=0xffffff
   if variant=='ct24-target':data[setup+3]=1;data[setup+34]=0xffffff
   if variant=='bilinear':data[setup]|=16384
   if variant=='stq':data[setup]&=np.uint32(0xffffffff^16)
   prm[:7]=[0,prim,setup,nt,lists,0,0];prm[9]=0xffffffff;prm[10]=0xffffffff
   vram=np.zeros(6144*nt,np.uint32)
   for y in range(32):
    for x in range(64):
     for k in range(nt):vram[int(addresses[y,x])*nt+k]=0x80000000|((x*scale+k%scale)&255)|(((y*scale+k//scale)&255)<<8)
   vals={0:vram,1:tables,2:prm,3:data,4:np.zeros(512,np.uint32),5:np.zeros(1,np.uint32),6:np.zeros(1,np.uint32),7:np.zeros(1,np.uint32)}
   # Explicit ABI layout avoids backend optimization-dependent reflection.
   layout=d.create_bind_group_layout(entries=[{'binding':i,'visibility':wgpu.ShaderStage.COMPUTE,'buffer':{'type':'uniform' if i==2 else 'read-only-storage' if i in [1,3,6] else 'storage'}} for i in range(8)])
   pl=d.create_pipeline_layout(bind_group_layouts=[layout]);p=d.create_compute_pipeline(layout=pl,compute={'module':m,'entry_point':'raster','constants':{'SCALE':scale,'TILE':16,'HAS_MIP':False,'HAS_HD':False,'HAS_EXACT_RT':native}})
   bs={i:d.create_buffer_with_data(data=v,usage=(wgpu.BufferUsage.UNIFORM if i==2 else wgpu.BufferUsage.STORAGE)|wgpu.BufferUsage.COPY_SRC) for i,v in vals.items()}
   g=d.create_bind_group(layout=layout,entries=[{'binding':i,'resource':{'buffer':b}} for i,b in bs.items()]);e=d.create_command_encoder();c=e.begin_compute_pass();c.set_pipeline(p);c.set_bind_group(0,g);c.dispatch_workgroups(nt);c.end();d.queue.submit([e.finish()]);out=np.frombuffer(d.queue.read_buffer(bs[0]),np.uint32)
   bad=0; tie_bad=0
   for y in range(1,15):
    for x in range(1,15):
     for k in range(nt):
      centre=0 if scale==1 else .5/scale-.5
      u=.5+(x+k%scale/scale+centre)*.5;v=.5+(y+k//scale/scale+centre)*.5
      wantx=(x+1)//2 if scale==1 else (2*scale*x+2*(k%scale)+1+scale)//4
      wanty=(y+1)//2 if scale==1 else (2*scale*y+2*(k//scale)+1+scale)//4
      want=0x80000000|(wantx&255)|((wanty&255)<<8)
      different=out[(2048+int(addresses[y,x]))*nt+k]!=want
      bad+=different
      # At least one source coordinate is an exact integer mathematically.
      tie=((2*scale*x+2*(k%scale)+1+scale)%4==0 or (2*scale*y+2*(k//scale)+1+scale)%4==0)
      tie_bad+=different and tie
   assert np.array_equal(out[:2048*nt],vram[:2048*nt]), 'source texture mutated'
   assert np.all(out[4096*nt:]==0), 'depth/guard page mutated'
   outside=[2048+int(addresses[y,x]) for y in range(32) for x in range(64) if x>=16 or y>=16]
   assert np.all(out.reshape(-1,nt)[outside]==0),'outside sprite bounds written'
   if variant=='supported':
    if native or scale==1:assert bad==0,(scale,native,bad)
    else:assert bad>0,'negative control must expose destination-phase sampling'
   elif not native:baselines[(scale,variant)]=out.copy()
   else:assert np.array_equal(out,baselines[(scale,variant)]),'refused format/filter path changed'
   results.append({'scale':scale,'variant':variant,'exact':native,'mismatches':int(bad),'integer_tie_mismatches':int(tie_bad)})
   print(scale,variant,native,bad,tie_bad,flush=True)
   for buffer in bs.values():buffer.destroy()
(work/'report.json').write_text(json.dumps({'scope':'production raster/sampler/frame write, actual GS tables and host coefficients; synthetic zoom2 fixture, not gameplay acceptance','adapter':dict(a.info),'results':results},indent=2)+'\n')
