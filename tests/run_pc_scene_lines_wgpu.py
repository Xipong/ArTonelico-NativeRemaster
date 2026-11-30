#!/usr/bin/env python3
"""Full production PC scene shader and actual discrete line/point vertex builder.
Synthetic line/point geometry, not retail assets or live owner integration.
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
    hw=(G/'hwdraw.cpp').read_text()
    code="""#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <vector>
#include <stdexcept>
"""+scope(hw,'struct Vtx {')+';\nstruct {std::vector<Vtx> vertices;} LV;\nfloat f(unsigned u){return std::bit_cast<float>(u); }\n'
    for name in ['void corner(', 'bool scene_line_channel(', 'bool scene_discrete_shape_ok(', 'void scene_discrete_shape_vertices(', 'void scene_shape_vertices(', 'std::uint32_t scene_edge(', 'void scene_discrete_target_edges(']:code+=scope(hw,name)+'\n'
    code+="""int main(int argc,char**argv){if(argc!=4)return 2;
 std::array<unsigned,28>r{};std::array<unsigned,40>s{};
 r[1]=1;r[6]=std::bit_cast<unsigned>(640.f);r[7]=std::bit_cast<unsigned>(448.f);r[13]=0x80251b11;scene_shape_vertices(r.data(),0);
 auto line=[&](float x,float y,float dx,float dy,unsigned c0,unsigned c1){
  r={};r[1]=2;r[4]=std::bit_cast<unsigned>(x);r[5]=std::bit_cast<unsigned>(y);r[6]=std::bit_cast<unsigned>(x+dx);r[7]=std::bit_cast<unsigned>(y+dy);r[8]=unsigned(std::max(std::abs(dx),std::abs(dy)));r[12]=c0;r[13]=c1;
  if(!scene_discrete_shape_ok(s.data(),r.data()))throw std::runtime_error("not admitted");
  scene_discrete_shape_vertices(r.data(),0);
 };
 line(100,70,32,0,0x80406020,0x80e080a0);
 line(180,110,32,32,0x80d247a3,0x80d247a3);
 line(-8,24,16,0,0x808080f0,0x808080f0);
 line(636,447,16,0,0x8070f010,0x8070f010);
 for(int x : {300,639,640}){r={};r[1]=3;r[4]=x;r[5]=200;r[12]=0x80ffe060;scene_discrete_shape_vertices(r.data(),0);}
 scene_discrete_target_edges(6,std::stoul(argv[2]),std::stoul(argv[3]),640,448);
 std::ofstream o(std::string(argv[1])+"/vertices.bin",std::ios::binary);o.write(reinterpret_cast<const char*>(LV.vertices.data()),LV.vertices.size()*sizeof(Vtx));
}
"""
    (work/'inputs.cpp').write_text(code)
    subprocess.run(['g++','-std=c++20','-O1',str(work/'inputs.cpp'),'-o',str(work/'inputs')],check=True)
    subprocess.run([str(work/'inputs'),str(work),'2560','1440'],check=True)

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--work-dir',type=Path,required=True);a=p.parse_args();work=a.work_dir.resolve();work.mkdir(parents=True,exist_ok=True)
    inputs(work)
    shader=(G/'hwdraw.wgsl').read_text()
    # Same optional-feature specialization as production build_layouts.
    start,end=shader.index('//DUAL_BEGIN'),shader.index('//DUAL_END');shader=shader[:start]+shader[end:]
    adapter=wgpu.gpu.request_adapter_sync(power_preference='low-power');device=adapter.request_device_sync()
    module=device.create_shader_module(code=shader)
    setups=np.zeros(96,np.uint32);setups[0]=2048;setups[3]=1
    values=[setups,np.zeros(1,np.uint32),np.array([640,448,0,1],np.float32),np.zeros(1,np.uint32),np.zeros(1,np.uint32),np.zeros(512,np.uint32)]
    buffers=[device.create_buffer_with_data(data=v,usage=wgpu.BufferUsage.UNIFORM if i==2 else wgpu.BufferUsage.STORAGE) for i,v in enumerate(values)]
    entries=[{'binding':i,'visibility':wgpu.ShaderStage.VERTEX|wgpu.ShaderStage.FRAGMENT,'buffer':{'type':'uniform' if i==2 else 'read-only-storage'}} for i in range(6)]
    entries.append({'binding':6,'visibility':wgpu.ShaderStage.FRAGMENT,'texture':{'sample_type':'unfilterable-float','view_dimension':'2d'}})
    layout=device.create_bind_group_layout(entries=entries);pl=device.create_pipeline_layout(bind_group_layouts=[layout])
    dummy=device.create_texture(size=(1,1,1),format='rgba8unorm',usage=wgpu.TextureUsage.TEXTURE_BINDING)
    group=device.create_bind_group(layout=layout,entries=[{'binding':i,'resource':{'buffer':buf}} for i,buf in enumerate(buffers)]+[{'binding':6,'resource':dummy.create_view()}])
    attrs=[{'shader_location':i,'format':fmt,'offset':off} for i,(fmt,off) in enumerate([('float32x2',0),('float32',8),('float32x4',12),('float32x3',28),('float32',40),('uint32',44)])]
    pipeline=device.create_render_pipeline(layout=pl,vertex={'module':module,'entry_point':'vs','buffers':[{'array_stride':48,'step_mode':'vertex','attributes':attrs}]},fragment={'module':module,'entry_point':'fs','targets':[{'format':'rgba8unorm'}]},primitive={'topology':'triangle-list','cull_mode':'none'})
    report={'scope':'production hwdraw vs/fs and discrete C++ builder; integer per-cell oracle, no retail acceptance','adapter':dict(adapter.info),'cases':[]}
    for width,height in [(2560,1440),(2557,1439)]:
        subprocess.run([str(work/'inputs'),str(work),str(width),str(height)],check=True)
        vertices=device.create_buffer_with_data(data=(work/'vertices.bin').read_bytes(),usage=wgpu.BufferUsage.VERTEX)
        target=device.create_texture(size=(width,height,1),format='rgba8unorm',usage=wgpu.TextureUsage.RENDER_ATTACHMENT|wgpu.TextureUsage.COPY_SRC)
        encoder=device.create_command_encoder();rp=encoder.begin_render_pass(color_attachments=[{'view':target.create_view(),'load_op':'clear','store_op':'store','clear_value':(0,0,0,0)}]);rp.set_pipeline(pipeline);rp.set_bind_group(0,group);rp.set_vertex_buffer(0,vertices);rp.draw((work/'vertices.bin').stat().st_size//48);rp.end();device.queue.submit([encoder.finish()])
        data=device.queue.read_texture({'texture':target},{'bytes_per_row':width*4,'rows_per_image':height},(width,height,1))
        out=np.frombuffer(data,np.uint8).reshape(height,width,4)
        x=(np.arange(width)+.5)*640/width;y=(np.arange(height)+.5)*448/height
        expected=np.empty((height,width,3),np.uint8);expected[:]=[17,27,37]
        def cell(cx,cy,color):
            mask=(x[None,:]>=cx)&(x[None,:]<cx+1)&(y[:,None]>=cy)&(y[:,None]<cy+1)
            expected[mask]=color
        def line(ax,ay,dx,dy,c0,c1):
            steps=int(max(abs(dx),abs(dy)))
            for k in range(max(steps,1)):
                t=k/steps if steps else 0
                cx=int(np.floor(ax+dx*t+.5));cy=int(np.floor(ay+dy*t+.5))
                color=[int(a+(b-a)*t) for a,b in zip(c0,c1)]
                cell(cx,cy,color)
        line(100,70,32,0,[32,96,64],[160,128,224])
        line(180,110,32,32,[163,71,210],[163,71,210])
        line(-8,24,16,0,[240,128,128],[240,128,128])
        line(636,447,16,0,[16,240,112],[16,240,112])
        for cx in [300,639,640]:cell(cx,200,[96,224,255])
        error=np.max(np.abs(out[...,:3].astype(int)-expected.astype(int)),axis=2)
        if np.any(error):
            yy,xx=np.nonzero(error)
            print([(int(cx),int(cy),float(x[cx]),float(y[cy]),out[cy,cx,:3].tolist(),expected[cy,cx].tolist()) for cx,cy in zip(xx[:40],yy[:40])])
        assert not np.any(error), (width,height,int(error.max()),int(np.count_nonzero(error)))
        report['cases'].append({'extent':[width,height],'pixels':width*height,'max_rgb_error':int(error.max()),'mismatch_pixels':int(np.count_nonzero(error))})
        target.destroy()
    (work/'report.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))
if __name__=='__main__':main()
