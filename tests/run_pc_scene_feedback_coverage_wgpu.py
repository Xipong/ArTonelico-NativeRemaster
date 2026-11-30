#!/usr/bin/env python3
"""Exercise real scene_batch strip coverage, with its former geometry as control.

Synthetic framebuffer effects, not a retail title-screen capture. The companion
title-strip test covers the game's separate uploaded-texture background path.
"""
from pathlib import Path
import argparse
import hashlib
import json
import subprocess

import numpy as np
from hal_test_support import hal_wgpu as wgpu

from run_pc_scene_feedback_bounds_wgpu import GPU, build_producer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    work = parser.parse_args().work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    producers = []
    for legacy in (True, False):
        folder = work / ('before' if legacy else 'after')
        folder.mkdir(exist_ok=True)
        build_producer(folder, legacy_coverage=legacy)
        producers.append(folder)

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
    attributes = [{'shader_location': i, 'format': fmt, 'offset': offset} for i, (fmt, offset) in enumerate(
        [('float32x2', 0), ('float32', 8), ('float32x4', 12), ('float32x3', 28), ('float32', 40), ('uint32', 44)])]
    pipeline = device.create_render_pipeline(
        layout=device.create_pipeline_layout(bind_group_layouts=[layout]),
        vertex={'module': module, 'entry_point': 'vs', 'buffers': [
            {'array_stride': 48, 'step_mode': 'vertex', 'attributes': attributes}]},
        fragment={'module': module, 'entry_point': 'fs', 'targets': [{'format': 'rgba8unorm'}]},
        primitive={'topology': 'triangle-list', 'cull_mode': 'none'})
    cases = []
    for width, height in [(1920, 1080), (1914, 1436), (2557, 1439), (3840, 2160)]:
      for wide in (False, True):
        errors = []
        for folder in producers:
            subprocess.run([str(folder / 'producer'), str(folder), str(width), str(height), str(int(wide)), '0'], check=True)
            plans = np.fromfile(folder / 'plans.bin', np.uint32).reshape(-1, 14)
            vertices = device.create_buffer_with_data(data=(folder / 'vertices.bin').read_bytes(), usage=wgpu.BufferUsage.VERTEX)
            values = [np.fromfile(folder / 'setups.bin', np.uint32), np.zeros(1, np.uint32),
                      np.array([640, 448, height, 1], np.float32), np.zeros(1, np.uint32),
                      np.zeros(1, np.uint32), np.zeros(512, np.uint32)]
            buffers = [device.create_buffer_with_data(data=value, usage=wgpu.BufferUsage.UNIFORM if i == 2 else wgpu.BufferUsage.STORAGE)
                       for i, value in enumerate(values)]
            initial = np.empty((height, width, 4), np.uint8)
            initial[:] = [128, 64, 32, 64]
            target = device.create_texture(size=(width, height, 1), format='rgba8unorm',
                usage=wgpu.TextureUsage.RENDER_ATTACHMENT | wgpu.TextureUsage.COPY_SRC | wgpu.TextureUsage.COPY_DST)
            shadow = device.create_texture(size=(width, height, 1), format='rgba8unorm',
                usage=wgpu.TextureUsage.TEXTURE_BINDING | wgpu.TextureUsage.COPY_DST)
            device.queue.write_texture({'texture': target}, initial,
                {'bytes_per_row': width * 4, 'rows_per_image': height}, (width, height, 1))
            group = device.create_bind_group(layout=layout, entries=[
                {'binding': i, 'resource': {'buffer': buffer}} for i, buffer in enumerate(buffers)] +
                [{'binding': 6, 'resource': shadow.create_view()}])
            encoder = device.create_command_encoder()
            for plan in plans:
                x, y, w, h = map(int, plan[4:8])
                encoder.copy_texture_to_texture({'texture': target, 'origin': (x, y, 0)},
                    {'texture': shadow, 'origin': (x, y, 0)}, (w, h, 1))
                render = encoder.begin_render_pass(color_attachments=[
                    {'view': target.create_view(), 'load_op': 'load', 'store_op': 'store'}])
                render.set_pipeline(pipeline)
                render.set_bind_group(0, group)
                render.set_vertex_buffer(0, vertices)
                render.set_scissor_rect(*map(int, plan[10:14]))
                render.draw(int(plan[9]), 1, int(plan[8]))
                render.end()
            device.queue.submit([encoder.finish()])
            out = np.frombuffer(device.queue.read_texture({'texture': target},
                {'bytes_per_row': width * 4, 'rows_per_image': height}, (width, height, 1)), np.uint8).reshape(height, width, 4)
            expected = initial.copy()
            x = (np.arange(width) + .5) / width
            covered = (x >= .125) & (x < .875) if wide else np.ones(width, bool)
            expected[:, covered] = [112, 56, 28, 128]
            bad = np.any(out != expected, axis=2)
            errors.append({'pixels': int(np.count_nonzero(bad)),
                           'rows': np.flatnonzero(np.any(bad[:, covered], axis=1)).tolist()})
            target.destroy()
            shadow.destroy()
            vertices.destroy()
            for buffer in buffers:
                buffer.destroy()
        assert errors[1]['pixels'] == 0, (width, height, wide, errors)
        item = {'extent': [width, height], 'widescreen': wide,
                'pixels_compared': width * height, 'before': errors[0], 'after': errors[1]}
        cases.append(item)
        print(json.dumps(item), flush=True)
    assert sum(case['before']['pixels'] for case in cases) > 0, 'old geometry did not reproduce gaps'
    report = {'adapter': dict(adapter.info), 'source_sha256': {
        name: hashlib.sha256((GPU / name).read_bytes()).hexdigest() for name in ('hwdraw.cpp', 'hwdraw.wgsl')}, 'cases': cases}
    (work / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
