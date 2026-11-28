"""Read back the live PC-scene HD sampler, without game data or a window."""
import argparse
import json
from pathlib import Path
import struct

import wgpu

from cpp_source import scope

ROOT = Path(__file__).resolve().parents[1]
SHADER = ROOT / 'upstream/runtime/runtime/src/gs/gpu/hwdraw.wgsl'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    args = parser.parse_args()
    args.work_dir.mkdir(parents=True, exist_ok=True)

    source = SHADER.read_text()
    names = ('fn unpack(', 'fn pc_hd_wrap(', 'struct SceneTexture {', 'fn pc_hd_rgb565(',
             'fn pc_hd_decode(', 'fn pc_hd_tap(', 'fn pc_hd_texture(', 'fn pc_hd_linear(',
             'fn pc_round_sample(', 'fn pc_hd_sample(')
    code = '''@group(0) @binding(0) var<storage,read> scene_arena:array<u32>;
@group(0) @binding(1) var<storage,read> setups:array<u32>;
@group(0) @binding(2) var<storage,read_write> output:array<u32>;
'''
    code += '\n'.join(scope(source, name) for name in names)
    code += '''
@compute @workgroup_size(1) fn probe() {
    let p = vec4<u32>(pc_hd_sample(0u, vec2<f32>(1.75), setups[0] != 0u));
    output[0] = p.x | (p.y << 8u) | (p.z << 16u) | (p.w << 24u);
}
'''
    adapter = wgpu.gpu.request_adapter_sync(power_preference='low-power')
    device = adapter.request_device_sync()
    module = device.create_shader_module(label='PC scene HD sampler', code=code)
    pipeline = device.create_compute_pipeline(layout='auto', compute={'module': module, 'entry_point': 'probe'})
    layout = pipeline.get_bind_group_layout(0)
    cases = []

    # Both encodings represent columns of transparent red and alpha-128 green.
    selectors = [int(x >= 2) for _ in range(4) for x in range(4)]
    alpha = 0x8000 | sum(index << (16+3*i) for i, index in enumerate(selectors))
    bc3 = [alpha & 0xffffffff, alpha >> 32, 0x07e0f800,
           sum(index << (2*i) for i, index in enumerate(selectors))]
    rgba8 = [0x8000ff00 if index else 0x000000ff for index in selectors]
    for fmt, payload in ((3, bc3), (4, rgba8)):
        for painted in (False, True):
            for bilinear in (False, True):
                words = [8, 4, 4, 0, 0, 4, 4, fmt | (256 if painted else 0), *payload]
                setups = [0] * 46
                setups[0] = int(bilinear)
                setups[15] = 2 | (2 << 8)
                buffers = [device.create_buffer_with_data(data=struct.pack(f'<{len(values)}I', *values),
                                                          usage=wgpu.BufferUsage.STORAGE)
                           for values in (words, setups)]
                out = device.create_buffer(size=4, usage=wgpu.BufferUsage.STORAGE | wgpu.BufferUsage.COPY_SRC)
                group = device.create_bind_group(layout=layout, entries=[
                    {'binding': i, 'resource': {'buffer': buf}} for i, buf in enumerate([*buffers, out])])
                encoder = device.create_command_encoder()
                probe = encoder.begin_compute_pass()
                probe.set_pipeline(pipeline)
                probe.set_bind_group(0, group)
                probe.dispatch_workgroups(1)
                probe.end()
                device.queue.submit([encoder.finish()])
                actual, = struct.unpack('<I', device.queue.read_buffer(out))
                # At x=1.75, nearest selects red; bilinear uses 3/4 red and
                # 1/4 green. Alpha is interpolated independently, not scaled.
                expected = 0x200040bf if bilinear and not painted else 0x000000ff
                case = {'format': fmt, 'painted': painted, 'bilinear': bilinear,
                        'rgba': actual, 'expected': expected}
                assert actual == expected, case
                cases.append(case)
    report = {'adapter': dict(adapter.info), 'cases': cases, 'cases_passed': len(cases),
              'scope': 'production pc_hd_sample with synthetic BC3/RGBA8; not full draw/game'}
    (args.work_dir / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
