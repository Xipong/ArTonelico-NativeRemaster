#!/usr/bin/env python3
"""Compare full-scissor and bounded feedback copies using real scene_batch/shader.

The C++ producer exports its actual vertices, setups, scissors and copy ops.
Only the copy rectangles differ between the two GPU runs. No retail data needed.
"""
from pathlib import Path
import argparse
import hashlib
import json
import re
import subprocess

import numpy as np
from hal_test_support import hal_wgpu as wgpu

from test_pc_scene_feedback import source
from test_pc_scene_sprite_owner import scope

ROOT = Path(__file__).resolve().parents[1]
GPU = ROOT / 'upstream/runtime/runtime/src/gs/gpu'


def build_producer(work, legacy_coverage=False):
    hw = (GPU / 'hwdraw.cpp').read_text()
    code = '#include <fstream>\n#include <string>\n' + source()
    code = re.sub(r'struct Vtx\{[^}]*\};', scope(hw, 'struct Vtx {') + ';', code)
    stub = scope(code, 'void scene_shape_vertices(')
    code = code.replace(stub, scope(hw, 'void corner(') + '\n' + scope(hw, 'void scene_shape_vertices('))
    if not legacy_coverage:
        stub = scope(code, 'void scene_feedback_target_edges(')
        code = code.replace(stub, scope(hw, 'void scene_feedback_target_edges('))
    code += r'''
int main(int argc,char **argv) {
 if(argc!=6)return 2;
 using namespace live;
 SC=Scene{};SD=DeferredScene{};LV={};LV.cap_bytes=1ull<<30;
 SC.width=std::stoul(argv[2]);SC.height=std::stoul(argv[3]);
 SC.logical_w=640;SC.logical_h=448;SC.widescreen=std::stoul(argv[4]);
 const auto mode=std::stoul(argv[5]);
 std::array<unsigned,80>s{};
 s[0]=s[40]=2048;s[3]=s[43]=1;s[10]=s[50]=639u<<16;s[11]=s[51]=447u<<16;
 s[40]|=2|16|8192;s[52]=64;s[53]=10;s[54]=1;s[55]=10|(9<<8);s[60]=128;
 const auto sprite=[&](float x,float y,float w,float h,int dx,int dy,bool feedback) {
  std::array<unsigned,28>r{};r[0]=feedback?1:0;r[1]=1;
  if(mode==2&&feedback){r[1]|=0x100;dx+=8;dy+=8;}
  const auto put=[&](unsigned at,float value){r[at]=std::bit_cast<unsigned>(value);};
  put(4,x);put(5,y);put(6,w);put(7,h);r[13]=0x80707070;
  put(15,x*16+dx);put(16,y*16+dy);put(18,(x+w)*16+dx);put(19,(y+h)*16+dy);put(20,1);
  SceneBatch b{};b.prims=r.data();b.prim_count=1;b.setups=s.data();b.setup_count=2;
  b.fbp=64;b.fbw=10;b.fpsm=1;b.maxx=639;b.maxy=447;scene_batch(b,false,~0u,{});
  assert(SC.valid);
 };
 sprite(0,0,640,448,0,0,false);
 if(mode==0) {
  for(unsigned strip=0;strip<14;++strip)sprite(0,strip*32.f,640,31.9375f,0,0,true);
 } else {
  if(mode==2)s[40]|=16384;
  for(unsigned strip=0;strip<12;++strip) {
   const int sign=strip&1?-1:1;
   // Alternate the whole scissor with an explicit smaller source clip.
   s[50]=strip%3?639u<<16:96u|(543u<<16);
   if(mode==1)sprite(64.25f,16.0625f+strip*32,511.6875f,31.9375f,sign*48,sign*32,true);
   else sprite(64,16.f+strip*32,512,32,sign*160,sign*28,true);
  }
 }
 std::vector<unsigned>plans;
 for(std::size_t i=0;i<LV.ops.size();++i)if(LV.ops[i].kind==LOp::Copy) {
  assert(i+1<LV.ops.size());const auto &draw=LV.ops[i+1];assert(draw.kind==LOp::Draw&&draw.run_count==1);
  const auto &run=LV.runs[draw.run_first];const auto si=LV.vertices[run.first_vertex].si;
  const auto *setup=LV.setups.data()+std::size_t(si)*kHwSetup;
  const std::int32_t shift[]{std::bit_cast<int>(setup[44]),std::bit_cast<int>(setup[45])};
  unsigned old[4];assert(scene_feedback_copy(run.scissor,shift,old,setup+46));
  plans.insert(plans.end(),old,old+4);plans.insert(plans.end(),LV.ops[i].rect,LV.ops[i].rect+4);
  plans.push_back(run.first_vertex);plans.push_back(run.vertices);
  plans.insert(plans.end(),run.scissor,run.scissor+4);
 }
 const auto save=[&](const char*name,const auto &data){std::ofstream out(std::string(argv[1])+"/"+name,std::ios::binary);out.write(reinterpret_cast<const char*>(data.data()),data.size()*sizeof(data[0]));};
 save("vertices.bin",LV.vertices);save("setups.bin",LV.setups);save("plans.bin",plans);
}
'''
    (work / 'producer.cpp').write_text(code)
    subprocess.run(['g++', '-std=c++20', '-O1', '-I'+str(GPU), '-I'+str(GPU.parents[2]/'include'),
                    str(work / 'producer.cpp'), '-o', str(work / 'producer')], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    args = parser.parse_args()
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    build_producer(work)
    shader = (GPU / 'hwdraw.wgsl').read_text()
    shader = shader[:shader.index('//DUAL_BEGIN')] + shader[shader.index('//DUAL_END'):]
    adapter = wgpu.gpu.request_adapter_sync(power_preference='low-power')
    device = adapter.request_device_sync()
    module = device.create_shader_module(code=shader)
    entries = [{'binding': i, 'visibility': wgpu.ShaderStage.VERTEX | wgpu.ShaderStage.FRAGMENT,
                'buffer': {'type': 'uniform' if i == 2 else 'read-only-storage'}} for i in range(6)]
    entries.append({'binding': 6, 'visibility': wgpu.ShaderStage.FRAGMENT,
                    'texture': {'sample_type': 'unfilterable-float', 'view_dimension': '2d'}})
    layout = device.create_bind_group_layout(entries=entries)
    attrs = [{'shader_location': i, 'format': fmt, 'offset': offset} for i, (fmt, offset) in enumerate(
        [('float32x2', 0), ('float32', 8), ('float32x4', 12), ('float32x3', 28), ('float32', 40), ('uint32', 44)])]
    pipeline = device.create_render_pipeline(layout=device.create_pipeline_layout(bind_group_layouts=[layout]),
        vertex={'module': module, 'entry_point': 'vs', 'buffers': [{'array_stride': 48, 'step_mode': 'vertex', 'attributes': attrs}]},
        fragment={'module': module, 'entry_point': 'fs', 'targets': [{'format': 'rgba8unorm'}]},
        primitive={'topology': 'triangle-list', 'cull_mode': 'none'})
    report = []
    for width, height in [(1920, 1080), (2557, 1439), (3840, 2160)]:
      for wide in [False, True]:
       for mode in range(3):
        subprocess.run([str(work / 'producer'), str(work), str(width), str(height), str(int(wide)), str(mode)], check=True)
        vertices = device.create_buffer_with_data(data=(work / 'vertices.bin').read_bytes(), usage=wgpu.BufferUsage.VERTEX)
        setups = np.fromfile(work / 'setups.bin', np.uint32)
        plans = np.fromfile(work / 'plans.bin', np.uint32).reshape(-1, 14)
        values = [setups, np.zeros(1, np.uint32), np.array([640, 448, height, 1], np.float32),
                  np.zeros(1, np.uint32), np.zeros(1, np.uint32), np.zeros(512, np.uint32)]
        buffers = [device.create_buffer_with_data(data=value, usage=wgpu.BufferUsage.UNIFORM if i == 2 else wgpu.BufferUsage.STORAGE)
                   for i, value in enumerate(values)]
        initial = np.random.default_rng(20261120).integers(0, 256, (height, width, 4), dtype=np.uint8)
        outputs = []
        for bounded in [False, True]:
            target = device.create_texture(size=(width, height, 1), format='rgba8unorm',
                usage=wgpu.TextureUsage.RENDER_ATTACHMENT | wgpu.TextureUsage.COPY_SRC | wgpu.TextureUsage.COPY_DST)
            shadow = device.create_texture(size=(width, height, 1), format='rgba8unorm',
                usage=wgpu.TextureUsage.TEXTURE_BINDING | wgpu.TextureUsage.COPY_DST)
            device.queue.write_texture({'texture': target}, initial, {'bytes_per_row': width * 4, 'rows_per_image': height}, (width, height, 1))
            group = device.create_bind_group(layout=layout, entries=[{'binding': i, 'resource': {'buffer': b}} for i, b in enumerate(buffers)] +
                [{'binding': 6, 'resource': shadow.create_view()}])
            encoder = device.create_command_encoder()
            for plan in plans:
                x, y, w, h = map(int, plan[4:8] if bounded else plan[:4])
                encoder.copy_texture_to_texture({'texture': target, 'origin': (x, y, 0)},
                    {'texture': shadow, 'origin': (x, y, 0)}, (w, h, 1))
                render = encoder.begin_render_pass(color_attachments=[{'view': target.create_view(), 'load_op': 'load', 'store_op': 'store'}])
                render.set_pipeline(pipeline)
                render.set_bind_group(0, group)
                render.set_vertex_buffer(0, vertices)
                render.set_scissor_rect(*map(int, plan[10:14]))
                render.draw(int(plan[9]), 1, int(plan[8]))
                render.end()
            device.queue.submit([encoder.finish()])
            outputs.append(np.frombuffer(device.queue.read_texture({'texture': target},
                {'bytes_per_row': width * 4, 'rows_per_image': height}, (width, height, 1)), np.uint8).copy())
            target.destroy()
            shadow.destroy()
        assert np.array_equal(*outputs), (width, height, wide, mode, np.count_nonzero(outputs[0] != outputs[1]))
        old_pixels = sum(int(p[2]) * int(p[3]) for p in plans)
        new_pixels = sum(int(p[6]) * int(p[7]) for p in plans)
        assert new_pixels < old_pixels // 8
        item = {'extent': [width, height], 'widescreen': wide, 'mode': ['identity_strips', 'translated_fractional', 'bilinear'][mode],
                'snapshots': len(plans), 'pixels_compared': width * height, 'max_rgba_error': 0,
                'copied_pixels_before': old_pixels, 'copied_pixels_after': new_pixels,
                'copied_bytes_before': old_pixels * 4, 'copied_bytes_after': new_pixels * 4}
        print(json.dumps(item), flush=True)
        report.append(item)
        vertices.destroy()
        for buffer in buffers:
            buffer.destroy()
    hashes = {name: hashlib.sha256((GPU / name).read_bytes()).hexdigest() for name in ['hwdraw.cpp', 'hwdraw.wgsl']}
    (work / 'report.json').write_text(json.dumps({'adapter': dict(adapter.info), 'source_sha256': hashes, 'cases': report}, indent=2))


if __name__ == '__main__':
    main()
