#!/usr/bin/env python3
"""Full production PC scene shader, actual vertex builder and GS swizzle tables.
Synthetic overlapping PABE sprites; not retail or full live-owner integration.
Needs g++, wgpu-py and numpy; writes only into --work-dir.
"""
from pathlib import Path
import argparse, json, os, subprocess
from functools import lru_cache
import numpy as np
from hal_test_support import hal_wgpu as wgpu
from test_pc_scene_sprite_owner import scope
ROOT=Path(__file__).resolve().parents[1]
G=ROOT/'upstream/runtime/runtime/src/gs/gpu'

def inputs(work):
    hw=(G/'hwdraw.cpp').read_text();gs=(G.parent/'gs.cpp').read_text()
    start=gs.index('std::uint32_t g_off32[');end=gs.index('void raise(std::uint32_t bit)',start)
    code='''#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <vector>
constexpr unsigned kMemorySize=4u<<20; std::uint8_t g_memory[kMemorySize];
'''+gs[start:end]+scope(gs,'void swizzle_tables(')+'\n'
    code+=scope(hw,'struct Vtx {')+';\nstruct {std::vector<Vtx> vertices;} LV;\nfloat f(unsigned u){return std::bit_cast<float>(u);}\n'
    code+=scope(hw,'void corner(')+'\n'+scope(hw,'void scene_shape_vertices(')+'\n'
    code+='''int main(int argc,char**argv){if(argc!=2)return 2;build_tables();
 auto save=[&](const char*name,const auto &v){std::ofstream o(std::string(argv[1])+"/"+name,std::ios::binary);o.write(reinterpret_cast<const char*>(v.data()),v.size()*sizeof(v[0]));};
 std::vector<unsigned> tables;swizzle_tables(tables);save("tables.bin",tables);
 std::vector<unsigned> mem(1048576,0);
 for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x)mem[2048+g_off32[y][x]/4]=((x%4==0?0u:x%4==1?127u:x%4==2?128u:255u)<<24)|(13+11*x)|((21+9*y)<<8)|(75u<<16);
 save("vram.bin",mem);
 auto sprite=[&](float x,float y,float w,float h,unsigned color,unsigned si,unsigned z){std::array<unsigned,28>r{};r[1]=1;r[4]=std::bit_cast<unsigned>(x);r[5]=std::bit_cast<unsigned>(y);r[6]=std::bit_cast<unsigned>(w);r[7]=std::bit_cast<unsigned>(h);r[13]=color;r[24]=z;r[18]=r[19]=std::bit_cast<unsigned>(256.f);r[20]=std::bit_cast<unsigned>(1.f);scene_shape_vertices(r.data(),si);};
 sprite(0,0,640,448,0x80251b11,0,0);
 sprite(100.3125f,80.1875f,80,79.75f,0x80ffffff,1,8388608);
 sprite(140.3125f,80.1875f,80,79.75f,0x80ffffff,1,8388608);
 sprite(100.3125f,80,120,80,0x8000ff00,0,4194304);
 sprite(100.3125f,80,120,80,0x80ff0000,0,8388608);
 save("vertices.bin",LV.vertices);
}
'''
    (work/'inputs.cpp').write_text(code)
    subprocess.run(['g++','-std=c++20','-O1',str(work/'inputs.cpp'),'-o',str(work/'inputs')],check=True)
    subprocess.run([str(work/'inputs'),str(work)],check=True)

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--work-dir',type=Path,required=True);a=p.parse_args();work=a.work_dir.resolve();work.mkdir(parents=True,exist_ok=True)
    inputs(work)
    shader=(G/'hwdraw.wgsl').read_text()
    # Same optional-feature specialization as production build_layouts.
    start,end=shader.index('//DUAL_BEGIN'),shader.index('//DUAL_END');shader=shader[:start]+shader[end:]
    adapter=wgpu.gpu.request_adapter_sync(power_preference='low-power');device=adapter.request_device_sync()
    module=device.create_shader_module(code=shader)
    setups=np.zeros(96,np.uint32);setups[0]=2048;setups[3]=1
    # Decal alpha comes from the real swizzled texture: 0,127,128,255.
    setups[48]=2048|1024|8|16|2|512|8192
    setups[51]=1;setups[54]=0x31;setups[55]=(1<<20)|(2<<14)|(2<<16)|(1<<18)|(2<<8)
    setups[57]=64;setups[60]=32;setups[61]=1;setups[62]=0;setups[63]=4|(4<<8);setups[73:78]=[8192,1,0,6|(5<<4),0xffffffff]
    values=[setups,np.zeros(1,np.uint32),np.array([640,448,0,1],np.float32),np.fromfile(work/'vram.bin',np.uint32),np.fromfile(work/'tables.bin',np.uint32),np.zeros(512,np.uint32)]
    buffers=[device.create_buffer_with_data(data=v,usage=wgpu.BufferUsage.UNIFORM if i==2 else wgpu.BufferUsage.STORAGE|wgpu.BufferUsage.COPY_DST) for i,v in enumerate(values)]
    entries=[{'binding':i,'visibility':wgpu.ShaderStage.VERTEX|wgpu.ShaderStage.FRAGMENT,'buffer':{'type':'uniform' if i==2 else 'read-only-storage'}} for i in range(6)]
    entries.append({'binding':6,'visibility':wgpu.ShaderStage.FRAGMENT,'texture':{'sample_type':'unfilterable-float','view_dimension':'2d'}})
    layout=device.create_bind_group_layout(entries=entries);pl=device.create_pipeline_layout(bind_group_layouts=[layout])
    dummy=device.create_texture(size=(1,1,1),format='rgba8unorm',usage=wgpu.TextureUsage.TEXTURE_BINDING)
    group=device.create_bind_group(layout=layout,entries=[{'binding':i,'resource':{'buffer':buf}} for i,buf in enumerate(buffers)]+[{'binding':6,'resource':dummy.create_view()}])
    attrs=[{'shader_location':i,'format':fmt,'offset':off} for i,(fmt,off) in enumerate([('float32x2',0),('float32',8),('float32x4',12),('float32x3',28),('float32',40),('uint32',44)])]
    @lru_cache(None)
    def pipe(compare,gate,reverse,mask,depth_only=False,two_pass=False):
        blend={'color':{'src_factor':'one','dst_factor':'one','operation':'reverse-subtract' if reverse else 'add'},
               'alpha':{'src_factor':'one','dst_factor':'zero','operation':'add'}}
        target={'format':'rgba8unorm','write_mask':mask}
        if gate==1 and not depth_only:target['blend']=blend
        return device.create_render_pipeline(layout=pl,vertex={'module':module,'entry_point':'vs','buffers':[{'array_stride':48,'step_mode':'vertex','attributes':attrs}]},fragment={'module':module,'entry_point':'fs','constants':{'DEPTH_ONLY':depth_only,'PABE_PASS':gate,'BMODE':(3 if reverse else 2) if gate==1 and not depth_only else 0,'BFAC':1 if gate==1 else 0},'targets':[target]},primitive={'topology':'triangle-list','cull_mode':'none'},depth_stencil={'format':'depth32float','depth_write_enabled':depth_only or not two_pass,'depth_compare':compare})
    vertices=device.create_buffer_with_data(data=(work/'vertices.bin').read_bytes(),usage=wgpu.BufferUsage.VERTEX)
    report=[]
    cases=[
        # CT24, original additive coverage and new subtraction.
        (1,False,False,True), (1,True,False,True),
        # CT32: observe alpha, then exercise the frame alpha mask.
        (0,False,False,False), (0,True,False,True), (0,True,True,False),
    ]
    for width,height in [(1280,896),(1365,767),(2560,1440)]:
      for compare in ['greater','greater-equal']:
       for index,(psm,reverse,mask_alpha,fba) in enumerate(cases + [cases[2],cases[3],cases[2],cases[3]]):
        fail=0 if index<len(cases) else 1+(index-len(cases))//2
        atest=fail!=0 or compare=='greater-equal'
        mask=7 if psm or mask_alpha else 15
        base_mask=7 if psm else 15
        setups[3]=setups[51]=psm
        setups[52]=0xff000000 if mask_alpha else 0
        setups[48]=(int(setups[48]) & ~4096) | (4096 if fba else 0)
        # ATE KEEP with alpha>127, including rejected low PABE samples.
        setups[48]=(int(setups[48]) & ~64) | (64 if atest else 0)
        # Choose references that include samples of both PABE gates
        # among successes and/or failures. Exercises the ungated Z pass.
        setups[55]=(1<<20)|(2<<16)|(1<<18)|(2<<8)|6|(fail<<4)|((2<<12) if reverse else (2<<14))
        aref=0 if fail==1 else (128 if fail==2 else 127)
        setups[56]=aref
        device.queue.write_buffer(buffers[0],0,setups)
        target=device.create_texture(size=(width,height,1),format='rgba8unorm',usage=wgpu.TextureUsage.RENDER_ATTACHMENT|wgpu.TextureUsage.COPY_SRC)
        depth=device.create_texture(size=(width,height,1),format='depth32float',usage=wgpu.TextureUsage.RENDER_ATTACHMENT)
        encoder=device.create_command_encoder();rp=encoder.begin_render_pass(color_attachments=[{'view':target.create_view(),'load_op':'clear','store_op':'store','clear_value':(0,0,0,0)}],depth_stencil_attachment={'view':depth.create_view(),'depth_load_op':'clear','depth_store_op':'store','depth_clear_value':0})
        rp.set_bind_group(0,group);rp.set_vertex_buffer(0,vertices)
        rp.set_pipeline(pipe('always',0,False,base_mask));rp.draw(6,1,0)
        # Same paired-per-shape schedule as production, gates must never both
        # write a sample (especially GREATER with an earlier depth write).
        for shape in [1,2]:
          for gate in [1,2]:
            rp.set_pipeline(pipe(compare,gate,reverse if gate==1 else False,mask,two_pass=fail!=0))
            rp.draw(6,1,shape*6)
          if fail:
            rp.set_pipeline(pipe(compare,1,reverse,0,depth_only=True))
            rp.draw(6,1,shape*6)
        rp.set_pipeline(pipe(compare,0,False,base_mask));rp.draw(6,1,18);rp.draw(6,1,24)
        rp.end();device.queue.submit([encoder.finish()])
        out=np.frombuffer(device.queue.read_texture({'texture':target},{'bytes_per_row':width*4,'rows_per_image':height},(width,height,1)),np.uint8).reshape(height,width,4)
        x=(np.arange(width)+.5)*640/width;y=(np.arange(height)+.5)*448/height
        expected=np.empty((height,width,4),np.int32);expected[:]=[17,27,37,0 if psm else 128];z=np.zeros((height,width),np.int32)
        for left in [100.3125,140.3125]:
          mask=(x[None,:]>=left)&(x[None,:]<left+80)&(y[:,None]>=80.1875)&(y[:,None]<159.9375)
          u=np.clip(np.floor((x-left)*16/80).astype(int),0,15);v=np.clip(np.floor((y-80.1875)*16/79.75).astype(int),0,15)
          alpha=np.array([0,127,128,255])[u%4]
          passed=(alpha[None,:]>aref) if atest else True
          mask &= (8388608>=z) if compare=='greater-equal' else (8388608>z)
          zmask=mask & (True if fail==2 else passed)
          mask &= True if fail==1 else passed
          rgb=np.stack(np.broadcast_arrays(13+11*u[None,:],21+9*v[:,None],75),axis=-1)
          # Same signed shift as the GS reference: subtraction rounds
          # negative products DOWN, not towards zero.
          blended=np.clip(expected[...,:3]+(((-rgb if reverse else rgb)*64)>>7),0,255)
          expected[...,:3][mask]=np.where((alpha[None,:,None]&128)!=0,blended,rgb)[mask]
          if not psm and not mask_alpha:
              expected[...,3][mask]=np.broadcast_to(alpha[None,:] | (128 if fba else 0), mask.shape)[mask]
          z[zmask]=8388608
        for zz,color in [(4194304,[0,255,0]),(8388608,[0,0,255])]:
          mask=(x[None,:]>=100.3125)&(x[None,:]<220.3125)&(y[:,None]>=80)&(y[:,None]<160)
          mask &= (zz>=z) if compare=='greater-equal' else (zz>z)
          expected[mask]=color+[0 if psm else 128];z[mask]=zz
        error=np.abs(out.astype(int)-expected);assert not np.any(error),(width,height,compare,atest,psm,reverse,mask_alpha,fba,fail,error.max(),np.count_nonzero(error))
        report.append({'extent':[width,height],'depth_compare':compare,'alpha_test':atest,'afail':fail,'format':'CT24' if psm else 'CT32','reverse_subtract':reverse,'alpha_masked':mask_alpha,'forced_alpha_bit':fba,'pixels':width*height,'max_rgba_error':int(error.max())})
        target.destroy();depth.destroy()
    print(json.dumps(report,indent=2));(work/'report.json').write_text(json.dumps(report,indent=2))
if __name__=='__main__':main()
