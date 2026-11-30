#!/usr/bin/env python3
"""Full production PC scene shader, actual vertex builder and GS swizzle tables.
Synthetic sprite-only geometry, not retail assets or live owner integration.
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
 auto sprite=[&](float x,float y,float w,float h,unsigned color,unsigned si){std::array<unsigned,28>r{};r[1]=1;r[4]=std::bit_cast<unsigned>(x);r[5]=std::bit_cast<unsigned>(y);r[6]=std::bit_cast<unsigned>(w);r[7]=std::bit_cast<unsigned>(h);r[13]=color;r[18]=r[19]=std::bit_cast<unsigned>(256.f);r[20]=std::bit_cast<unsigned>(1.f);scene_shape_vertices(r.data(),si);};
 sprite(0,0,640,448,0x80251b11,0);
 sprite(100.265625f,70.375f,27.5f,19.25f,0x80808080,1);
 sprite(180.125f,110.25f,5.75f,10.5f,0x80d247a3,0);
 save("vertices.bin",LV.vertices);
}
'''
    (work/'inputs.cpp').write_text(code)
    subprocess.run(['g++','-std=c++20','-O1',str(work/'inputs.cpp'),'-o',str(work/'inputs')],check=True)
    subprocess.run([str(work/'inputs'),str(work)],check=True)

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--work-dir',type=Path,required=True);p.add_argument('--scan-mask',type=int,choices=range(4),default=0);a=p.parse_args();work=a.work_dir.resolve();work.mkdir(parents=True,exist_ok=True)
    inputs(work)
    shader=(G/'hwdraw.wgsl').read_text()
    # Same optional-feature specialization as production build_layouts.
    start,end=shader.index('//DUAL_BEGIN'),shader.index('//DUAL_END');shader=shader[:start]+shader[end:]
    adapter=wgpu.gpu.request_adapter_sync(power_preference='low-power');device=adapter.request_device_sync()
    module=device.create_shader_module(code=shader)
    setups=np.zeros(96,np.uint32);setups[0]=2048;setups[3]=1;setups[7]=a.scan_mask<<28
    b=48;setups[b]=2048|2|16|8192;setups[b+3]=1;setups[b+7]=(1<<20)|(a.scan_mask<<28);setups[b+15]=4|(4<<8);setups[b+25:b+30]=[8192,1,0,86,0xffffffff]
    values=[setups,np.zeros(1,np.uint32),np.array([640,448,0,1],np.float32),np.fromfile(work/'vram.bin',np.uint32),np.fromfile(work/'tables.bin',np.uint32),np.zeros(512,np.uint32)]
    buffers=[device.create_buffer_with_data(data=v,usage=(wgpu.BufferUsage.UNIFORM|wgpu.BufferUsage.COPY_DST) if i==2 else wgpu.BufferUsage.STORAGE) for i,v in enumerate(values)]
    entries=[{'binding':i,'visibility':wgpu.ShaderStage.VERTEX|wgpu.ShaderStage.FRAGMENT,'buffer':{'type':'uniform' if i==2 else 'read-only-storage'}} for i in range(6)]
    entries.append({'binding':6,'visibility':wgpu.ShaderStage.FRAGMENT,'texture':{'sample_type':'unfilterable-float','view_dimension':'2d'}})
    layout=device.create_bind_group_layout(entries=entries);pl=device.create_pipeline_layout(bind_group_layouts=[layout])
    dummy=device.create_texture(size=(1,1,1),format='rgba8unorm',usage=wgpu.TextureUsage.TEXTURE_BINDING)
    group=device.create_bind_group(layout=layout,entries=[{'binding':i,'resource':{'buffer':buf}} for i,buf in enumerate(buffers)]+[{'binding':6,'resource':dummy.create_view()}])
    attrs=[{'shader_location':i,'format':fmt,'offset':off} for i,(fmt,off) in enumerate([('float32x2',0),('float32',8),('float32x4',12),('float32x3',28),('float32',40),('uint32',44)])]
    pipeline=device.create_render_pipeline(layout=pl,vertex={'module':module,'entry_point':'vs','buffers':[{'array_stride':48,'step_mode':'vertex','attributes':attrs}]},fragment={'module':module,'entry_point':'fs','targets':[{'format':'rgba8unorm'}]},primitive={'topology':'triangle-list','cull_mode':'none'})
    vertices=device.create_buffer_with_data(data=(work/'vertices.bin').read_bytes(),usage=wgpu.BufferUsage.VERTEX)
    report={'scope':'production hwdraw vs/fs and C++ scene_shape_vertices; synthetic original CT32 texture and sprites, no resampling input, no retail acceptance','adapter':dict(adapter.info),'scan_mask':a.scan_mask,'cases':[]}
    for width,height in [(2560,1440),(2557,1439)]:
        device.queue.write_buffer(buffers[2],0,np.array([640,448,height,1],np.float32))
        target=device.create_texture(size=(width,height,1),format='rgba8unorm',usage=wgpu.TextureUsage.RENDER_ATTACHMENT|wgpu.TextureUsage.COPY_SRC)
        encoder=device.create_command_encoder();rp=encoder.begin_render_pass(color_attachments=[{'view':target.create_view(),'load_op':'clear','store_op':'store','clear_value':(0,0,0,0)}]);rp.set_pipeline(pipeline);rp.set_bind_group(0,group);rp.set_vertex_buffer(0,vertices);rp.draw(18);rp.end();device.queue.submit([encoder.finish()])
        data=device.queue.read_texture({'texture':target},{'bytes_per_row':width*4,'rows_per_image':height},(width,height,1))
        out=np.frombuffer(data,np.uint8).reshape(height,width,4)
        x=(np.arange(width)+.5)*640/width;y=(np.arange(height)+.5)*448/height
        expected=np.empty((height,width,3),np.uint8);expected[:]=[17,27,37]
        inside=(x[None,:]>=100.265625)&(x[None,:]<127.765625)&(y[:,None]>=70.375)&(y[:,None]<89.625)
        u=np.clip(np.floor((x-100.265625)*16/27.5).astype(int),0,15);v=np.clip(np.floor((y-70.375)*16/19.25).astype(int),0,15)
        texture=np.stack(np.broadcast_arrays(11+13*u[None,:],19+11*v[:,None],np.full((height,width),73)),axis=-1)
        expected[inside]=texture[inside]
        solid=(x[None,:]>=180.125)&(x[None,:]<185.875)&(y[:,None]>=110.25)&(y[:,None]<120.75)
        expected[solid]=[163,71,210]
        visible=np.ones(height,dtype=bool)
        if a.scan_mask>=2:
            visible=(np.floor(y).astype(int)&1)!=(a.scan_mask&1)
            expected[~visible]=0
        error=np.max(np.abs(out[...,:3].astype(int)-expected.astype(int)),axis=2)
        # Hardware rasterizers may quantize vertex locations to a subpixel
        # grid before interpolation. Only permit the immediate adjacent texel
        # within 1/64 texel of an analytic boundary, never a generic RGB error.
        fu=(x-100.265625)*16/27.5;fv=(y-70.375)*16/19.25
        au=(out[...,0].astype(int)-11)/13;av=(out[...,1].astype(int)-19)/11
        uv_ok=(au==u[None,:]) | ((np.abs(au-u[None,:])==1)&(np.abs(fu[None,:]-np.rint(fu[None,:]))<=1/64))
        uv_ok&=(av==v[:,None]) | ((np.abs(av-v[:,None])==1)&(np.abs(fv[:,None]-np.rint(fv[:,None]))<=1/64))
        adjacent=inside & visible[:,None] & uv_ok & (out[...,2]==73)
        assert not np.any((error!=0)&~adjacent), (width,height,int(error.max()),int(np.count_nonzero((error!=0)&~adjacent)))
        boundary_pixels=int(np.count_nonzero(error))
        # Exact target centers must differ from nearest enlargement of the old
        # 640x448 sample grid within some one-guest-pixel footprints.
        ys=np.floor(y).astype(int);xs=np.floor(x).astype(int)
        edges=np.any(out[:,1:,:3]!=out[:,:-1,:3],axis=2)[:,xs[1:]==xs[:-1]].sum()+np.any(out[1:,:,:3]!=out[:-1,:,:3],axis=2)[ys[1:]==ys[:-1],:].sum()
        assert edges>100
        report['cases'].append({'extent':[width,height],'pixels':width*height,'max_rgb_error':int(error.max()),'adjacent_texel_boundary_pixels':boundary_pixels,'strict_nonboundary_rgb_error':0,'within_guest_pixel_edge_changes':int(edges),'triangles_submitted_as_guest_geometry':0})
        target.destroy()
    (work/'report.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))
if __name__=='__main__':main()
