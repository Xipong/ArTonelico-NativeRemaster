#!/usr/bin/env python3
"""Full production PC scene shader, actual vertex builder and GS swizzle tables.
Synthetic overlapping alpha-test/depth sprites; not retail or live owner integration.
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
 for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x)mem[2048+g_off32[y][x]/4]=0x80000000u|(11+13*x)|((19+11*y)<<8)|(73u<<16);
 save("vram.bin",mem);
 auto sprite=[&](float x,float y,float w,float h,unsigned color,unsigned si,unsigned z){std::array<unsigned,28>r{};r[1]=1;r[4]=std::bit_cast<unsigned>(x);r[5]=std::bit_cast<unsigned>(y);r[6]=std::bit_cast<unsigned>(w);r[7]=std::bit_cast<unsigned>(h);r[13]=color;r[24]=z;r[18]=r[19]=std::bit_cast<unsigned>(256.f);r[20]=std::bit_cast<unsigned>(1.f);scene_shape_vertices(r.data(),si);};
 sprite(0,0,640,448,0x80251b11,0,0);
 // Same footprints: failed/passed alpha writes depth .5, behind green
 // must not overwrite either; equal blue distinguishes GEQUAL from GREATER.
 sprite(100.3125f,80,80,80,0x40d247a3,1,8388608);
 sprite(200.3125f,80,80,80,0xc0d247a3,1,8388608);
 sprite(150.3125f,80,70,80,0xc000eeee,1,4194304);
 sprite(100.3125f,80,180,80,0x8000ff00,0,4194304);
 sprite(100.3125f,80,180,80,0x80ff0000,0,8388608);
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
    setups[48]=2048|64|512;setups[51]=1;setups[54]=0x31;setups[55]=6|(2<<4)|(2<<8);setups[56]=128
    values=[setups,np.zeros(1,np.uint32),np.array([640,448,0,1],np.float32),np.fromfile(work/'vram.bin',np.uint32),np.fromfile(work/'tables.bin',np.uint32),np.zeros(512,np.uint32)]
    buffers=[device.create_buffer_with_data(data=v,usage=wgpu.BufferUsage.UNIFORM if i==2 else wgpu.BufferUsage.STORAGE) for i,v in enumerate(values)]
    entries=[{'binding':i,'visibility':wgpu.ShaderStage.VERTEX|wgpu.ShaderStage.FRAGMENT,'buffer':{'type':'uniform' if i==2 else 'read-only-storage'}} for i in range(6)]
    entries.append({'binding':6,'visibility':wgpu.ShaderStage.FRAGMENT,'texture':{'sample_type':'unfilterable-float','view_dimension':'2d'}})
    layout=device.create_bind_group_layout(entries=entries);pl=device.create_pipeline_layout(bind_group_layouts=[layout])
    dummy=device.create_texture(size=(1,1,1),format='rgba8unorm',usage=wgpu.TextureUsage.TEXTURE_BINDING)
    group=device.create_bind_group(layout=layout,entries=[{'binding':i,'resource':{'buffer':buf}} for i,buf in enumerate(buffers)]+[{'binding':6,'resource':dummy.create_view()}])
    attrs=[{'shader_location':i,'format':fmt,'offset':off} for i,(fmt,off) in enumerate([('float32x2',0),('float32',8),('float32x4',12),('float32x3',28),('float32',40),('uint32',44)])]
    @lru_cache(None)
    def pipe(compare,depth_only=False,two_pass=False):
        return device.create_render_pipeline(layout=pl,vertex={'module':module,'entry_point':'vs','buffers':[{'array_stride':48,'step_mode':'vertex','attributes':attrs}]},fragment={'module':module,'entry_point':'fs','constants':{'DEPTH_ONLY':depth_only},'targets':[{'format':'rgba8unorm','write_mask':0 if depth_only else 7}]},primitive={'topology':'triangle-list','cull_mode':'none'},depth_stencil={'format':'depth32float','depth_write_enabled':depth_only or not two_pass,'depth_compare':compare})
    vertices=device.create_buffer_with_data(data=(work/'vertices.bin').read_bytes(),usage=wgpu.BufferUsage.VERTEX)
    report=[]
    for width,height in [(2560,1440),(2557,1439)]:
      for compare in ['greater','greater-equal']:
        target=device.create_texture(size=(width,height,1),format='rgba8unorm',usage=wgpu.TextureUsage.RENDER_ATTACHMENT|wgpu.TextureUsage.COPY_SRC)
        depth=device.create_texture(size=(width,height,1),format='depth32float',usage=wgpu.TextureUsage.RENDER_ATTACHMENT)
        encoder=device.create_command_encoder();rp=encoder.begin_render_pass(color_attachments=[{'view':target.create_view(),'load_op':'clear','store_op':'store','clear_value':(0,0,0,0)}],depth_stencil_attachment={'view':depth.create_view(),'depth_load_op':'clear','depth_store_op':'store','depth_clear_value':0})
        rp.set_bind_group(0,group);rp.set_vertex_buffer(0,vertices)
        rp.set_pipeline(pipe('always'));rp.draw(6,1,0)
        # Match production per-shape ordering, not a run-wide colour/depth split.
        for shape in [1,2,3]:
          rp.set_pipeline(pipe(compare,two_pass=True));rp.draw(6,1,shape*6)
          rp.set_pipeline(pipe(compare,depth_only=True));rp.draw(6,1,shape*6)
        rp.set_pipeline(pipe(compare));rp.draw(6,1,24);rp.draw(6,1,30)
        rp.end();device.queue.submit([encoder.finish()])
        data=device.queue.read_texture({'texture':target},{'bytes_per_row':width*4,'rows_per_image':height},(width,height,1))
        out=np.frombuffer(data,np.uint8).reshape(height,width,4)[...,:3]
        x=(np.arange(width)+.5)*640/width;y=(np.arange(height)+.5)*448/height
        expected=np.empty((height,width,3),np.uint8);expected[:]=[17,27,37]
        def box(a,b):return (x[None,:]>=a)&(x[None,:]<b)&(y[:,None]>=80)&(y[:,None]<160)
        expected[box(200.3125,280.3125)]=[163,71,210]
        expected[box(180.3125,200.3125)]=[0,0,255]
        if compare=='greater-equal':expected[box(100.3125,280.3125)]=[0,0,255]
        error=np.abs(out.astype(int)-expected.astype(int));assert not np.any(error),(width,height,compare,error.max(),np.count_nonzero(error))
        report.append({'extent':[width,height],'depth_compare':compare,'pixels':width*height,'max_rgb_error':int(error.max())})
        target.destroy();depth.destroy()
    print(json.dumps(report,indent=2));(work/'report.json').write_text(json.dumps(report,indent=2))
if __name__=='__main__':main()
