"""Full production WGSL module, offscreen integer BC sampler readback; no assets."""
from pathlib import Path
import argparse,json,random
import numpy as np
from hal_test_support import hal_wgpu as wgpu
ROOT=Path(__file__).resolve().parents[1]
# Endpoint expansion is bit replication (not rounded normalization).
def rgb(v):
 r,g,b=(v>>11)&31,(v>>5)&63,v&31
 return [(r<<3)|(r>>2),(g<<2)|(g>>4),(b<<3)|(b>>2)]
def oracle(block,f,p):
 raw=int.from_bytes(block,'little')
 if f==4:return [(raw>>(8*c))&255 for c in range(4)]
 off=0 if f==1 else 8
 a=int.from_bytes(block[off:off+2],'little');b=int.from_bytes(block[off+2:off+4],'little')
 n=(int.from_bytes(block[off+4:off+8],'little')>>(2*p))&3
 ca,cb=rgb(a),rgb(b);alpha=255
 colors=[ca,cb,[(2*x+y)//3 for x,y in zip(ca,cb)],[(x+2*y)//3 for x,y in zip(ca,cb)]]
 if f==1 and a<=b:
  colors[2]=[(x+y)//2 for x,y in zip(ca,cb)];colors[3]=[0,0,0]
  if n==3:alpha=0
 if f==2:alpha=((raw>>(4*p))&15)*17
 if f==3:
  a0,a1=block[0],block[1];idx=(int.from_bytes(block[2:8],'little')>>(3*p))&7
  al=[a0,a1]
  al+=([(a0*(8-i)+a1*(i-1))//7 for i in range(2,8)] if a0>a1 else [(a0*(6-i)+a1*(i-1))//5 for i in range(2,6)]+[0,255])
  alpha=al[idx]
 return colors[n]+[alpha]
def main():
 parser=argparse.ArgumentParser();parser.add_argument('--out',type=Path,required=True);args=parser.parse_args()
 source=(ROOT/'upstream/runtime/runtime/src/gs/gpu/hwdraw.wgsl').read_text()
 a,b=source.index('//DUAL_BEGIN'),source.index('//DUAL_END');source=source[:a]+source[b:]
 source+="""
 @group(1) @binding(0) var<storage,read_write> result:array<u32>;
 @compute @workgroup_size(64) fn bc_probe(@builtin(global_invocation_id) id:vec3<u32>){
 let w=scene_arena[1];let h=scene_arena[2];if(id.x>=w*h){return;}
 let t=SceneTexture(4u,scene_arena[0],vec2<u32>(w,h),vec2<i32>(i32(w),i32(h)),vec2<i32>(0),vec2<i32>(1),vec2<u32>(1),vec2<u32>(0),vec2<u32>(0));
 let c=vec4<u32>(pc_hd_tap(t,vec2<i32>(i32(id.x%w),i32(id.x/w))));
 result[id.x]=c.x|(c.y<<8u)|(c.z<<16u)|(c.w<<24u);
 }"""
 device=wgpu.gpu.request_adapter_sync().request_device_sync()
 module=device.create_shader_module(code=source);pipe=device.create_compute_pipeline(layout='auto',compute={'module':module,'entry_point':'bc_probe'})
 rng=random.Random(927);cases=[]
 for f in [1,2,3,4]:
  for w,h in [(4,4),(5,7),(8,8)]:
   size=4 if f==4 else 8 if f==1 else 16
   count=w*h if f==4 else ((w+3)//4)*((h+3)//4)
   for variant in range(8):
    blocks=[bytes(rng.randrange(256) for _ in range(size)) for _ in range(count)]
    # Guarantee transparent BC1, both BC3 interpolation tables and every index,
    # including alpha index crossing the low/high word boundary.
    if f==1:blocks[0]=bytes([0,0,255,255])+bytes([255]*4)
    if f==3:
     inds=sum((p%8)<<(p*3) for p in range(16)).to_bytes(6,'little')
     blocks[0]=bytes([32,128] if variant%2 else [128,32])+inds+blocks[0][8:]
    payload=np.frombuffer(b''.join(blocks),np.uint32)
    data=np.concatenate([np.array([f,w,h,0],np.uint32),payload])
    buf=device.create_buffer_with_data(data=data,usage=wgpu.BufferUsage.STORAGE)
    out=device.create_buffer(size=w*h*4,usage=wgpu.BufferUsage.STORAGE|wgpu.BufferUsage.COPY_SRC)
    groups=[device.create_bind_group(layout=pipe.get_bind_group_layout(i),entries=[{'binding':1 if i==0 else 0,'resource':{'buffer':buf if i==0 else out}}]) for i in range(2)]
    enc=device.create_command_encoder();cp=enc.begin_compute_pass();cp.set_pipeline(pipe)
    for i,g in enumerate(groups):cp.set_bind_group(i,g)
    cp.dispatch_workgroups((w*h+63)//64);cp.end();device.queue.submit([enc.finish()])
    actual=np.frombuffer(device.queue.read_buffer(out),np.uint8).reshape(-1,4)
    expected=[]
    for y in range(h):
     for x in range(w):
      index=y*w+x if f==4 else (y//4)*((w+3)//4)+x//4
      expected.append(oracle(blocks[index],f,(y%4)*4+x%4))
    assert np.array_equal(actual,np.array(expected,np.uint8)),(f,w,h,variant)
    cases.append([f,w,h,variant]);buf.destroy();out.destroy()
 args.out.parent.mkdir(parents=True,exist_ok=True);args.out.write_text(json.dumps({'cases':len(cases),'raw_rgba_exact':True,'scope':'full production WGSL pc_hd_tap; compute offscreen readback, not retail draw'}));print('PASS',len(cases),'BC/RGBA cases')
if __name__=='__main__':main()
