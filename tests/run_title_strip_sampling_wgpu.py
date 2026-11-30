#!/usr/bin/env python3
"""Retail title strip geometry, synthetic pixels, real producer/scene_batch/shader.

The retail witness establishes fourteen 640x32 CT24 uploads with (.5,.5) to
(640.5,32.5) UVs. Filter/wrap state is inherited, so exercise both point/linear
and repeat/clamp. Zeroing only the new source flag is the old-sampler control.
An independently edge-padded texture, sampled with the old shader path, is the
reference: identical geometry/interpolation, no precision tolerance at seams.
See https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/title-strip-source-witness.json for the original instruction trace.
This is an offscreen renderer regression, not a live-game performance result.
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
from test_static_sprite_sampling import producer_source

ROOT = Path(__file__).resolve().parents[1]
GPU = ROOT / 'upstream/runtime/runtime/src/gs/gpu'


def build_producer(work):
    hw = (GPU / 'hwdraw.cpp').read_text()
    gs = (GPU.parent / 'gs.cpp').read_text()
    code = '#include <cstring>\n#include <fstream>\n#include <string>\n#include <vector>\n' + producer_source()
    a = gs.index('std::uint32_t g_off32[')
    b = gs.index('void raise(std::uint32_t bit)', a)
    code += 'std::uint8_t g_memory[kMemorySize]{};\n' + gs[a:b] + scope(gs, 'void swizzle_tables(') + '\n'
    body = source()
    body = re.sub(r'struct Vtx\{[^}]*\};', scope(hw, 'struct Vtx {') + ';', body)
    body = body.replace(scope(body, 'void scene_shape_vertices('),
                        scope(hw, 'void corner(') + '\n' + scope(hw, 'void scene_shape_vertices('))
    # Controlled, disjoint source/target ownership; real admission still checks
    # the producer proof, UV footprint, replacement and pending-write gates.
    body = body.replace(scope(body, 'Pg scene_pages('),
                        'Pg scene_pages(unsigned bp,unsigned,unsigned,const Rect&){Pg p;p.set(bp==64?1:2);return p;}')
    for name in ('bool scene_static_sprite_bounds(', 'bool scene_texture_ok('):
        body = body.replace(scope(body, name), '')
    at = body.index('\n}\nvoid scene_batch(')
    body = body[:at] + '\n' + scope(hw, 'bool scene_static_sprite_bounds(') + '\n' + scope(hw, 'bool scene_texture_ok(') + body[at:]
    code += body
    code += r'''
int main(int argc,char **argv){
 if(argc!=8)return 2;
 using namespace live;
 SC=Scene{};SD=DeferredScene{};LV={};LV.cap_bytes=1ull<<30;
 SC.width=std::stoul(argv[2]);SC.height=std::stoul(argv[3]);SC.logical_w=640;SC.logical_h=448;
 // The synthetic VRAM input below fills these exact 320 CT24 blocks. Use
 // the real positive certificate; broader nominal allocation pages stay unknown.
 for(auto at=source_range.lo;at<source_range.hi;at+=256)g_scene_rgb_uploads.uploaded_block(at>>8,false);
 const bool linear=std::stoul(argv[4]),clamp=std::stoul(argv[5]),flip=std::stoul(argv[6]),clip=std::stoul(argv[7]);
 std::array<unsigned,80>s{};s[0]=s[40]=2048;s[3]=s[43]=1;
 s[10]=s[50]=639u<<16;s[11]=s[51]=447u<<16;
 s[40]|=2|16|8192|(linear?16384:0);s[47]=(clamp?1u:0u)*((1u<<24)|(1u<<26));
 s[52]=0x3000;s[53]=10;s[54]=1;s[55]=10|(5u<<8);s[60]=128;
 s[65]=0x300000;s[66]=10;s[67]=0;s[68]=86;s[69]=~0u;
 std::vector<unsigned>plans;
 const auto sprite=[&](unsigned strip,bool textured){
  std::array<unsigned,28>r{};r[0]=textured?1:0;r[1]=1;r[13]=0x80808080;
  const auto put=[&](unsigned at,float v){r[at]=std::bit_cast<unsigned>(v);};
  put(4,0);put(5,textured?strip*32.f:0.f);put(6,640);put(7,textured?32.f:448.f);
  put(15,8);put(18,10248);put(16,textured&&flip?504.f:8.f);put(19,textured&&flip?-8.f:520.f);put(20,1);
  if(textured){
   if(clamp)r[1]|=0x100; // broad enclosing GS range may include rendered allocation tail
   mark(true,s.data()+40,r.data());assert(r[1]==(1u|hw::kSceneStaticSprite|(clamp?0x100u:0u)));
  }
  const auto begin=LV.vertices.size();
  SceneBatch batch{};batch.prims=r.data();batch.prim_count=1;batch.setups=s.data();batch.setup_count=2;
  batch.fbp=64;batch.fbw=10;batch.fpsm=1;batch.maxx=639;batch.maxy=447;
  scene_batch(batch,false,~0u,{});assert(SC.valid);
  if(textured){
   assert(LV.vertices.size()==begin+6);const auto &run=LV.runs.back();
   const auto si=LV.vertices[begin].si;
   assert(LV.setups[si*48+41]==32&&LV.setups[si*48+42]==(639u<<16)&&LV.setups[si*48+43]==(31u<<16));
   plans.push_back(begin);plans.push_back(6);plans.push_back(strip);
   plans.insert(plans.end(),run.scissor,run.scissor+4);
  }
 };
 sprite(0,false);
 if(clip){s[50]=17u|(611u<<16);s[51]=5u|(442u<<16);}
 for(unsigned strip=0;strip<14;++strip)sprite(strip,true);
 const auto save=[&](const char*name,const auto &data){std::ofstream out(std::string(argv[1])+"/"+name,std::ios::binary);out.write(reinterpret_cast<const char*>(data.data()),data.size()*sizeof(data[0]));};
 save("vertices.bin",LV.vertices);save("setups.bin",LV.setups);save("plans.bin",plans);
 build_tables();std::vector<unsigned>tables;swizzle_tables(tables);save("tables.bin",tables);
 std::vector<unsigned>addresses;
 for(unsigned y=0;y<32;++y)for(unsigned x=0;x<1024;++x)addresses.push_back((0x300000+(x>>6)*8192+g_off32[y][x&63])/4);
 save("addresses.bin",addresses);
 addresses.clear();
 for(unsigned y=0;y<64;++y)for(unsigned x=0;x<1024;++x)addresses.push_back((0x300000+((y>>5)*16+(x>>6))*8192+g_off32[y&31][x&63])/4);
 save("reference-addresses.bin",addresses);
 // Invalid ownership/replacement must not enable the source clamp.
 auto *setup=s.data()+40;std::array<unsigned,28>r{};r[1]=1|hw::kSceneStaticSprite;
 const auto put=[&](unsigned at,float v){r[at]=std::bit_cast<unsigned>(v);};
 put(6,640);put(7,32);put(15,8);put(16,8);put(18,10248);put(19,520);
 std::array<unsigned,2>bounds;Pg writes;assert(scene_static_sprite_bounds(setup,r.data(),false,writes,bounds));
 assert(!scene_static_sprite_bounds(setup,r.data(),true,writes,bounds));
 writes.set(2);assert(!scene_static_sprite_bounds(setup,r.data(),false,writes,bounds));
 writes.reset();r[1]=1|0x100;assert(!scene_static_sprite_bounds(setup,r.data(),false,writes,bounds));
 r[1]|=hw::kSceneStaticSprite;assert(scene_static_sprite_bounds(setup,r.data(),false,writes,bounds));
 // Exercise refusals through actual scene_batch as well: a conservative
 // upscaled flag needs the producer certificate, and even a certificate
 // cannot bypass pending color/depth ownership checks.
 r[0]=1;r[13]=0x80808080;
 const auto color_pages=SC.color_pages,depth_pages=SC.depth_pages;
 for(unsigned rejected=0;rejected<3;++rejected){
  SC.valid=true;SC.color_pages=color_pages;SC.depth_pages=depth_pages;
  r[1]=1|0x100|(rejected?hw::kSceneStaticSprite:0);
  if(rejected==1)SC.color_pages.set(2);
  if(rejected==2)SC.depth_pages.set(2);
  const auto before=LV.vertices.size();
  SceneBatch batch{};batch.prims=r.data();batch.prim_count=1;batch.setups=s.data();batch.setup_count=2;
  batch.fbp=64;batch.fbw=10;batch.fpsm=1;batch.maxx=639;batch.maxy=447;
  scene_batch(batch,false,~0u,{});assert(!SC.valid&&LV.vertices.size()==before);
 }
}
'''
    (work / 'producer.cpp').write_text(code)
    subprocess.run(['g++', '-std=c++20', '-O1', '-I' + str(GPU), str(work / 'producer.cpp'),
                    '-o', str(work / 'producer')], check=True)


def interior_pixels(width, height, clip):
    x = (np.arange(width) + .5) * 640 / width
    y = (np.arange(height) + .5) * 448 / height
    strip = np.floor(y / 32).astype(int)
    local = y - strip * 32
    # Stay clear of a texel boundary by 1/64 texel: rasterizers can quantize
    # vertex locations before interpolation. The independent GPU reference
    # below has identical vertices, so its full-frame comparison is exact.
    interior = (x[None, :] < 639 - 1 / 64) & (local[:, None] < 31 - 1 / 64)
    if clip:
        visible = (x[None, :] >= 17) & (x[None, :] < 612) & (y[:, None] >= 5) & (y[:, None] < 443)
        interior &= visible
    return interior


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    args = parser.parse_args()
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    names = ['gpu.cpp', 'hwdraw.cpp', 'hwdraw.hpp', 'hwdraw.wgsl', 'sprite_texture_bounds.hpp']
    source_hashes = {name: hashlib.sha256((GPU / name).read_bytes()).hexdigest() for name in names}
    build_producer(work)
    shader = (GPU / 'hwdraw.wgsl').read_text()
    shader = shader[:shader.index('//DUAL_BEGIN')] + shader[shader.index('//DUAL_END'):]
    adapter = wgpu.gpu.request_adapter_sync(power_preference='low-power')
    device = adapter.request_device_sync()
    module = device.create_shader_module(code=shader)
    layout = device.create_bind_group_layout(entries=[
        {'binding': i, 'visibility': wgpu.ShaderStage.VERTEX | wgpu.ShaderStage.FRAGMENT,
         'buffer': {'type': 'uniform' if i == 2 else 'read-only-storage'}} for i in range(6)] + [
        {'binding': 6, 'visibility': wgpu.ShaderStage.FRAGMENT,
         'texture': {'sample_type': 'unfilterable-float', 'view_dimension': '2d'}}])
    attrs = [{'shader_location': i, 'format': fmt, 'offset': offset} for i, (fmt, offset) in enumerate(
        [('float32x2', 0), ('float32', 8), ('float32x4', 12), ('float32x3', 28), ('float32', 40), ('uint32', 44)])]
    pipeline = device.create_render_pipeline(layout=device.create_pipeline_layout(bind_group_layouts=[layout]),
        vertex={'module': module, 'entry_point': 'vs', 'buffers': [{'array_stride': 48, 'step_mode': 'vertex', 'attributes': attrs}]},
        fragment={'module': module, 'entry_point': 'fs', 'targets': [{'format': 'rgba8unorm'}]},
        primitive={'topology': 'triangle-list', 'cull_mode': 'none'})
    dummy = device.create_texture(size=(1, 1, 1), format='rgba8unorm', usage=wgpu.TextureUsage.TEXTURE_BINDING)
    yy, xx = np.indices((448, 640))
    art = np.stack(((xx * 3 + yy * 7) % 200 + 20, (xx * 2 + yy * 11) % 211 + 10,
                    (xx * 5 + yy * 3) % 199 + 30), axis=-1).astype(np.uint8)
    cases = [(w, h, linear, clamp, False, False) for w, h in [(1924, 1436), (2557, 1439)]
             for linear in [False, True] for clamp in [False, True]]
    cases += [(1280, 896, linear, False, True, True) for linear in [False, True]]
    report = []
    vram_buffers = []
    reference_buffers = []
    for width, height, linear, clamp, flip, clip in cases:
        subprocess.run([str(work / 'producer'), str(work), str(width), str(height),
                        *[str(int(v)) for v in (linear, clamp, flip, clip)]], check=True)
        if not vram_buffers:
            addresses = np.fromfile(work / 'addresses.bin', np.uint32).reshape(32, 1024)
            reference_addresses = np.fromfile(work / 'reference-addresses.bin', np.uint32).reshape(64, 1024)
            for strip in range(14):
                memory = np.zeros(1048576, np.uint32)
                memory[addresses] = 0x0000ff00  # a poisoned neighbour, not part of the 640-wide upload
                picture = art[strip * 32:(strip + 1) * 32].astype(np.uint32)
                memory[addresses[:, :640]] = picture[..., 0] | (picture[..., 1] << 8) | (picture[..., 2] << 16)
                vram_buffers.append(device.create_buffer_with_data(data=memory, usage=wgpu.BufferUsage.STORAGE))
                # A separate, larger allocation supplies genuine duplicate
                # edge texels instead of relying on the new UV clamp. Row 32
                # extends the bottom; repeat row 63 extends the mirrored top.
                # A 1024-pixel pitch avoids the retail pitch-640 alias between
                # the unused right tail and the next physical page row.
                padded = np.pad(picture, ((0, 32), (0, 384), (0, 0)), mode='edge')
                padded[63] = padded[0]
                reference_memory = np.zeros(1048576, np.uint32)
                reference_memory[reference_addresses] = padded[..., 0] | (padded[..., 1] << 8) | (padded[..., 2] << 16)
                reference_buffers.append(device.create_buffer_with_data(data=reference_memory, usage=wgpu.BufferUsage.STORAGE))
        vertices = device.create_buffer_with_data(data=(work / 'vertices.bin').read_bytes(), usage=wgpu.BufferUsage.VERTEX)
        setups = np.fromfile(work / 'setups.bin', np.uint32)
        plans = np.fromfile(work / 'plans.bin', np.uint32).reshape(-1, 7)
        values = [setups, np.zeros(1, np.uint32), np.array([640, 448, height, 1], np.float32),
                  np.zeros(1, np.uint32), np.fromfile(work / 'tables.bin', np.uint32), np.zeros(512, np.uint32)]
        buffers = [device.create_buffer_with_data(data=value,
            usage=(wgpu.BufferUsage.UNIFORM if i == 2 else wgpu.BufferUsage.STORAGE) | wgpu.BufferUsage.COPY_DST)
            for i, value in enumerate(values)]
        groups = [device.create_bind_group(layout=layout, entries=[
            {'binding': i, 'resource': {'buffer': vram if i == 3 else buffer}} for i, buffer in enumerate(buffers)] +
            [{'binding': 6, 'resource': dummy.create_view()}]) for vram in vram_buffers + reference_buffers]
        outputs = []
        for variant in ['before', 'after', 'reference']:
            words = setups.copy()
            if variant == 'reference':
                materials = words.reshape(-1, 48)
                original = (materials[:, 41] & 32) != 0
                materials[original, 15] = 10 | (6 << 8)
                materials[original, 13] = 16
                materials[original, 26] = 16
            if variant != 'after':
                words.reshape(-1, 48)[:, 41] &= np.uint32(~32 & 0xffffffff)
            device.queue.write_buffer(buffers[0], 0, words)
            target = device.create_texture(size=(width, height, 1), format='rgba8unorm',
                usage=wgpu.TextureUsage.RENDER_ATTACHMENT | wgpu.TextureUsage.COPY_SRC)
            encoder = device.create_command_encoder()
            render = encoder.begin_render_pass(color_attachments=[{'view': target.create_view(),
                'load_op': 'clear', 'store_op': 'store', 'clear_value': (0, 0, 0, 1)}])
            render.set_pipeline(pipeline)
            render.set_vertex_buffer(0, vertices)
            for plan in plans:
                render.set_bind_group(0, groups[int(plan[2]) + (14 if variant == 'reference' else 0)])
                render.set_scissor_rect(*map(int, plan[3:7]))
                render.draw(int(plan[1]), 1, int(plan[0]))
            render.end()
            device.queue.submit([encoder.finish()])
            outputs.append(np.frombuffer(device.queue.read_texture({'texture': target},
                {'bytes_per_row': width * 4, 'rows_per_image': height}, (width, height, 1)),
                np.uint8).reshape(height, width, 4).copy())
            target.destroy()
        expected, interior = outputs[2], interior_pixels(width, height, clip)
        error = np.abs(outputs[1].astype(int) - expected.astype(int))
        if error.max():
            np.save(work / 'failed-output.npy', outputs[1])
            np.save(work / 'failed-expected.npy', expected)
        assert not np.any(error), (width, height, linear, clamp, flip, clip, error.max(), np.count_nonzero(error))
        assert np.array_equal(outputs[0][interior], outputs[1][interior]), 'interior sampling changed'
        before = np.max(np.abs(outputs[0].astype(int) - expected.astype(int)), axis=2)
        assert np.count_nonzero(before) > 100, 'negative control did not reproduce the strip edge defect'
        item = {'extent': [width, height], 'linear': linear, 'clamp': clamp, 'mirrored_v': flip, 'scissor': clip,
                'conservative_upscaled_flag': clamp,
                'pixels': width * height, 'bad_pixels_before': int(np.count_nonzero(before)),
                'bad_pixels_after': int(np.count_nonzero(np.max(error, axis=2))),
                'max_rgba_error_after': int(error.max()), 'interior_byte_identical': True}
        print(json.dumps(item), flush=True)
        report.append(item)
        vertices.destroy()
        for buffer in buffers:
            buffer.destroy()
    assert source_hashes == {name: hashlib.sha256((GPU / name).read_bytes()).hexdigest() for name in names}, 'production sources changed during validation'
    (work / 'report.json').write_text(json.dumps({'adapter': dict(adapter.info),
        'reference': 'original sampler, independent edge-padded texture, identical geometry and interpolation',
        'rasterization': 'exact reference comparison shares hardware interpolation; analytic nearest thresholds can differ by one adjacent texel within 1/64 texel',
        'source_sha256': source_hashes,
        'producer_sha256': hashlib.sha256((work / 'producer.cpp').read_bytes()).hexdigest(),
        'cases': report}, indent=2))


if __name__ == '__main__':
    main()
