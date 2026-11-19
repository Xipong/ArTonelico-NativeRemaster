"""Production HD samplers: profile-specific nearest with exact alpha, no game data."""
from pathlib import Path
import argparse,json
import numpy as np
import wgpu
ROOT=Path(__file__).resolve().parents[1]
G=ROOT/'upstream/runtime/runtime/src/gs/gpu'
def scope(text,name):
    a=text.index(name);b=text.index('{',a);depth=1;i=b+1
    while depth:
        depth+=(text[i]=='{')-(text[i]=='}');i+=1
    return text[a:i]
def main():
    parser=argparse.ArgumentParser();parser.add_argument('--work-dir',type=Path,required=True);args=parser.parse_args();args.work_dir.mkdir(parents=True,exist_ok=True)
    gs=(G/'gs.wgsl').read_text();hw=(G/'hwdraw.wgsl').read_text()
    canonical=(ROOT/'native/at1_hd_sampling.wgsl').read_text()
    code='''@group(0) @binding(0) var<storage,read> data:array<u32>;
@group(0) @binding(1) var<storage,read> scene_arena:array<u32>;
@group(0) @binding(2) var<storage,read> setups:array<u32>;
@group(0) @binding(3) var<storage,read_write> output:array<u32>;
const EXPLICIT_FMA:bool=false;
const F_BILINEAR:u32=16384u;
struct Setup { hd:u32,tw:u32,th:u32,modes:u32,minu:u32,maxu:u32,minv:u32,maxv:u32,flags:u32 }
'''
    for name in ['fn lerp4(', 'fn has(', 'fn mode(', 'fn blend4(', 'fn hd_rgb565(', 'fn hd_wrap(', 'fn hd_tap(', 'fn sample_hd(']:code+=scope(gs,name)+'\n'
    for name in ['fn unpack(', 'fn pc_hd_wrap(', 'struct SceneTexture {', 'fn pc_hd_rgb565(', 'fn pc_hd_decode(', 'fn pc_hd_tap(',
                 'fn pc_hd_texture(', 'fn pc_hd_linear(', 'fn pc_round_sample(', 'fn pc_hd_sample(']:code+=scope(hw,name)+'\n'
    code+='''@compute @workgroup_size(1) fn probe(){
var s:Setup;s.hd=0u;s.tw=2u;s.th=2u;s.flags=setups[0];
output[0]=sample_hd(s,1.75,1.75);
let p=vec4<u32>(pc_hd_sample(0u,vec2<f32>(1.75),s.flags!=0u));output[1]=p.x|(p.y<<8u)|(p.z<<16u)|(p.w<<24u);
}'''
    # Execute both the embedded runtime sampler and the public source that
    # build/export authenticate. A synthetic copy made from either one alone
    # misses drift between them (including the packed nearest-format bit).
    canonical_code=code
    for name in ['fn hd_rgb565(', 'fn hd_wrap(', 'fn hd_tap(', 'fn sample_hd(']:
        canonical_code=canonical_code.replace(scope(gs,name),scope(canonical,name))
    adapter=wgpu.gpu.request_adapter_sync(power_preference='low-power');device=adapter.request_device_sync()
    pipelines={}
    for label,source in [('runtime',code),('canonical',canonical_code)]:
        module=device.create_shader_module(label=label,code=source)
        pipelines[label]=device.create_compute_pipeline(layout='auto',compute={'module':module,'entry_point':'probe'})
    cases=[]
    for fmt in [3,4]:
        if fmt==4:payload=[0xff if x<2 else 0x8000ff00 for y in range(4) for x in range(4)]
        else:
            alpha=sum((0 if x<2 else 1)<<(3*(y*4+x)) for y in range(4) for x in range(4))
            colors=sum((0 if x<2 else 1)<<(2*(y*4+x)) for y in range(4) for x in range(4))
            raw=0x8000|(alpha<<16);payload=[raw&0xffffffff,raw>>32,0x07e0f800,colors]
        for nearest in [False,True]:
            for filtered in [False,True]:
                values=np.array([8,4,4,0,0,4,4,fmt|(256 if nearest else 0),*payload],np.uint32)
                setup=np.zeros(48,np.uint32);setup[0]=16384 if filtered else 0;setup[15]=2|(2<<8)
                buffers=[device.create_buffer_with_data(data=v,usage=wgpu.BufferUsage.STORAGE) for v in [values,values,setup]]
                out=device.create_buffer(size=8,usage=wgpu.BufferUsage.STORAGE|wgpu.BufferUsage.COPY_SRC)
                expected=0xff if nearest or not filtered else 0x200040bf
                for label,pipeline in pipelines.items():
                    group=device.create_bind_group(layout=pipeline.get_bind_group_layout(0),entries=[{'binding':i,'resource':{'buffer':b}} for i,b in enumerate([*buffers,out])])
                    encoder=device.create_command_encoder();cp=encoder.begin_compute_pass();cp.set_pipeline(pipeline);cp.set_bind_group(0,group);cp.dispatch_workgroups(1);cp.end();device.queue.submit([encoder.finish()])
                    actual=np.frombuffer(device.queue.read_buffer(out),np.uint32).tolist()
                    assert actual[0]==expected,(label,fmt,nearest,filtered,actual,expected)
                    assert actual[1]==expected,(label,fmt,nearest,filtered,actual,expected)
                    cases.append({'source':label,'format':fmt,'painted':nearest,'gs_bilinear':filtered,'rgba':actual[0],'expected':expected,'pc_scene_checked':True})
    report={'adapter':dict(adapter.info),'cases':cases,'cases_passed':len(cases),'scope':'runtime and canonical production sampling functions, synthetic BC3/RGBA8; not full draw/game'}
    (args.work_dir/'report.json').write_text(json.dumps(report,indent=2));print(json.dumps(report,indent=2))
if __name__=='__main__':main()
