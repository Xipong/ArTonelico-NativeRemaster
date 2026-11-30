#!/usr/bin/env python3
"""Full production PC scene shader, actual vertex builder and GS swizzle tables.
Exact translated owned-target feedback; synthetic point sprites, not retail acceptance.
Needs g++, wgpu-py and numpy; writes only into --work-dir.
"""
from pathlib import Path
import argparse, json, os, subprocess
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
 auto sprite=[&](float x,float y,float w,float h,unsigned color,unsigned si){std::array<unsigned,28>r{};r[1]=1;r[4]=std::bit_cast<unsigned>(x);r[5]=std::bit_cast<unsigned>(y);r[6]=std::bit_cast<unsigned>(w);r[7]=std::bit_cast<unsigned>(h);r[13]=color;r[15]=std::bit_cast<unsigned>(x*16);r[16]=std::bit_cast<unsigned>(y*16);r[18]=std::bit_cast<unsigned>((x+w)*16);r[19]=std::bit_cast<unsigned>((y+h)*16);r[20]=std::bit_cast<unsigned>(1.f);scene_shape_vertices(r.data(),si);};
 sprite(0,0,640,448,0x80251b11,0);
 sprite(100.265625f,70.375f,27.5f,19.25f,0x808f7395,0);
 sprite(180.125f,110.25f,5.75f,10.5f,0x80d247a3,0);
 sprite(64,48,512,320,0x80404040,1);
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
    b=48;setups[b]=2048|2|16|8192;setups[b+3]=1;setups[b+15]=10|(9<<8);setups[b+20]=128;setups[b+41]=8
    values=[setups,np.zeros(1,np.uint32),np.array([640,448,0,1],np.float32),np.fromfile(work/'vram.bin',np.uint32),np.fromfile(work/'tables.bin',np.uint32),np.zeros(512,np.uint32)]
    buffers=[device.create_buffer_with_data(data=v,usage=wgpu.BufferUsage.UNIFORM if i==2 else wgpu.BufferUsage.STORAGE|wgpu.BufferUsage.COPY_DST) for i,v in enumerate(values)]
    entries=[{'binding':i,'visibility':wgpu.ShaderStage.VERTEX|wgpu.ShaderStage.FRAGMENT,'buffer':{'type':'uniform' if i==2 else 'read-only-storage'}} for i in range(6)]
    entries.append({'binding':6,'visibility':wgpu.ShaderStage.FRAGMENT,'texture':{'sample_type':'unfilterable-float','view_dimension':'2d'}})
    layout=device.create_bind_group_layout(entries=entries);pl=device.create_pipeline_layout(bind_group_layouts=[layout])
    dummy=device.create_texture(size=(1,1,1),format='rgba8unorm',usage=wgpu.TextureUsage.TEXTURE_BINDING)
    def group_for(view,setup_buf=None):return device.create_bind_group(layout=layout,entries=[{'binding':i,'resource':{'buffer':(setup_buf if i==0 and setup_buf is not None else buf)}} for i,buf in enumerate(buffers)]+[{'binding':6,'resource':view}])
    group=group_for(dummy.create_view())
    attrs=[{'shader_location':i,'format':fmt,'offset':off} for i,(fmt,off) in enumerate([('float32x2',0),('float32',8),('float32x4',12),('float32x3',28),('float32',40),('uint32',44)])]
    pipeline=device.create_render_pipeline(layout=pl,vertex={'module':module,'entry_point':'vs','buffers':[{'array_stride':48,'step_mode':'vertex','attributes':attrs}]},fragment={'module':module,'entry_point':'fs','constants':{},'targets':[{'format':'rgba8unorm'}]},primitive={'topology':'triangle-list','cull_mode':'none'})
    vertices=device.create_buffer_with_data(data=(work/'vertices.bin').read_bytes(),usage=wgpu.BufferUsage.VERTEX)
    report=[]
    for width,height in [(2560,1440),(2557,1439)]:
      for fmt,delta16 in [(0,64),(1,64),(0,2),(1,2)]:
        setups[48+14]=fmt;device.queue.write_buffer(buffers[0],0,setups)
        target=device.create_texture(size=(width,height,1),format='rgba8unorm',usage=wgpu.TextureUsage.RENDER_ATTACHMENT|wgpu.TextureUsage.COPY_SRC)
        shadow=device.create_texture(size=(width,height,1),format='rgba8unorm',usage=wgpu.TextureUsage.TEXTURE_BINDING|wgpu.TextureUsage.COPY_DST)
        snapshot_group=group_for(shadow.create_view())
        encoder=device.create_command_encoder()
        def render(load,grp,first,count,scissor=None):
            rp=encoder.begin_render_pass(color_attachments=[{'view':target.create_view(),'load_op':load,'store_op':'store','clear_value':(0,0,0,0)}]);rp.set_pipeline(pipeline);rp.set_bind_group(0,grp);rp.set_vertex_buffer(0,vertices);
            if scissor:rp.set_scissor_rect(*scissor)
            rp.draw(count,1,first);rp.end()
        render('clear',group,0,18)
        masks=[];shifts=[]
        for repeat in range(2):
            dx,dy=(delta16,-48) if repeat==0 else (-delta16,48)
            ox=(dx*width+640*8)//(640*16);oy=(dy*height+448*8)//(448*16)
            params=setups.copy();params[48+44]=ox&0xffffffff;params[48+45]=oy&0xffffffff
            params_buf=device.create_buffer_with_data(data=params,usage=wgpu.BufferUsage.STORAGE)
            translated_group=group_for(shadow.create_view(),params_buf)
            rect=(0,0,width,height) if repeat==0 else (333,221,1200,700)
            lo=(max(0,rect[0]+ox),max(0,rect[1]+oy));hi=(min(width,rect[0]+rect[2]+ox),min(height,rect[1]+rect[3]+oy))
            # Source copy, same spatial destination in the shadow, not draw box.
            encoder.copy_texture_to_texture({'texture':target,'origin':(*lo,0)},{'texture':shadow,'origin':(*lo,0)},(hi[0]-lo[0],hi[1]-lo[1],1))
            render('load',translated_group,18,6,rect)
            masks.append(rect);shifts.append((ox,oy))
        device.queue.submit([encoder.finish()])
        out=np.frombuffer(device.queue.read_texture({'texture':target},{'bytes_per_row':width*4,'rows_per_image':height},(width,height,1)),np.uint8).reshape(height,width,4)
        x=(np.arange(width)+.5)*640/width;y=(np.arange(height)+.5)*448/height
        expected=np.empty((height,width,3),np.uint8);expected[:]=[17,27,37]
        box=(x[None,:]>=100.265625)&(x[None,:]<127.765625)&(y[:,None]>=70.375)&(y[:,None]<89.625);expected[box]=[149,115,143]
        box=(x[None,:]>=180.125)&(x[None,:]<185.875)&(y[:,None]>=110.25)&(y[:,None]<120.75);expected[box]=[163,71,210]
        geometry=(x[None,:]>=64)&(x[None,:]<576)&(y[:,None]>=48)&(y[:,None]<368)
        yy,xx=np.indices((height,width))
        for rect,(ox,oy) in zip(masks,shifts):
            inside=geometry&(xx>=rect[0])&(xx<rect[0]+rect[2])&(yy>=rect[1])&(yy<rect[1]+rect[3])
            py,px=np.where(inside)
            snapshot=expected.copy();expected[py,px]=snapshot[py+oy,px+ox]//2
        err=np.abs(out[...,:3].astype(int)-expected.astype(int));assert not np.any(err),(width,height,fmt,err.max(),np.count_nonzero(err))
        assert np.all(out[...,3]==128) # CT32 stored alpha / CT24 TEXA=128
        report.append({'extent':[width,height],'texture_psm':fmt,'delta16':delta16,'snapshots':2,'physical_shifts':shifts,'pixels':width*height,'max_rgb_error':int(err.max()),'alpha':128})
        target.destroy();shadow.destroy()
    print(json.dumps(report,indent=2));(work/'report.json').write_text(json.dumps(report,indent=2))
if __name__=='__main__':main()
