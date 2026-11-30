"""Read back the live PC-scene HD sampler, without game data or a window."""
import argparse
import json
from pathlib import Path
import struct

from hal_test_support import hal_wgpu as wgpu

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
@compute @workgroup_size(1) fn probe(@builtin(global_invocation_id) gid: vec3<u32>) {
    // Probe parameters follow the 46-word production setup.
    let at = 46u + gid.x * 3u;
    let uv = vec2<f32>(bitcast<f32>(setups[at + 1u]), bitcast<f32>(setups[at + 2u]));
    let p = vec4<u32>(pc_hd_sample(0u, uv, setups[at] != 0u));
    output[gid.x] = p.x | (p.y << 8u) | (p.z << 16u) | (p.w << 24u);
}
'''
    adapter = wgpu.gpu.request_adapter_sync(power_preference='low-power')
    device = adapter.request_device_sync()
    module = device.create_shader_module(label='PC scene HD sampler', code=code)
    pipeline = device.create_compute_pipeline(layout='auto', compute={'module': module, 'entry_point': 'probe'})
    layout = pipeline.get_bind_group_layout(0)
    # Both encodings represent columns of transparent red and alpha-128 green.
    selectors = [int(x >= 2) for _ in range(4) for x in range(4)]
    alpha = 0x8000 | sum(index << (16+3*i) for i, index in enumerate(selectors))
    bc3 = [alpha & 0xffffffff, alpha >> 32, 0x07e0f800,
           sum(index << (2*i) for i, index in enumerate(selectors))]
    rgba8 = [0x8000ff00 if index else 0x000000ff for index in selectors]
    fixtures = []
    for fmt, payload in ((3, bc3), (4, rgba8)):
        for painted in (False, True):
            # Nearest selects red; unpainted bilinear mixes 3/4 red and 1/4 green.
            fixtures.append((fmt, payload, 2, False, painted, (
                ('style_nearest', (1.75, 1.75), False, 0x000000ff),
                ('style_bilinear', (1.75, 1.75), True, 0x000000ff if painted else 0x200040bf),
            )))

    # Exact lossless DDS readback: asymmetric RGB with raw alpha 0, 64, 128, 255.
    # The center blends and rounds all four channels independently.
    lossless = (
        ('nearest_top_left', (0, 0), False, 0x00102030),
        ('nearest_top_right', (1, 0), False, 0x40405060),
        ('nearest_bottom_left', (0, 1), False, 0x80708090),
        ('nearest_bottom_right', (1, 1), False, 0xffa0b0c0),
        ('clamp_low', (-1, -1), False, 0x00102030),
        ('clamp_high', (99, 99), False, 0xffa0b0c0),
        ('bilinear_center', (1, 1), True, 0x70586878),
    )
    fixtures += [
        (4, [0x00102030, 0x40405060, 0x80708090, 0xffa0b0c0], 1, True, False, lossless),
        (5, [0x00302010, 0x40605040, 0x80908070, 0xffc0b0a0], 1, True, False, lossless),
    ]

    cases = []
    for fmt, payload, size_exp, clamp, painted, probes in fixtures:
        size = 1 << size_exp
        words = [8, size, size, 0, 0, size, size, fmt | (256 if painted else 0), *payload]
        setups = [0] * 46
        setups[7] = ((1 << 24) | (1 << 26)) if clamp else 0
        setups[15] = size_exp | (size_exp << 8)
        probe_args = b''.join(struct.pack('<I2f', bilinear, *uv) for _, uv, bilinear, _ in probes)
        inputs = (struct.pack(f'<{len(words)}I', *words), struct.pack('<46I', *setups) + probe_args)
        buffers = [device.create_buffer_with_data(data=data, usage=wgpu.BufferUsage.STORAGE) for data in inputs]
        out = device.create_buffer(size=4 * len(probes), usage=wgpu.BufferUsage.STORAGE | wgpu.BufferUsage.COPY_SRC)
        group = device.create_bind_group(layout=layout, entries=[
            {'binding': i, 'resource': {'buffer': buf}} for i, buf in enumerate([*buffers, out])])
        encoder = device.create_command_encoder()
        probe = encoder.begin_compute_pass()
        probe.set_pipeline(pipeline)
        probe.set_bind_group(0, group)
        probe.dispatch_workgroups(len(probes))
        probe.end()
        device.queue.submit([encoder.finish()])
        readback = struct.unpack(f'<{len(probes)}I', device.queue.read_buffer(out))
        for actual, (name, _, bilinear, expected) in zip(readback, probes, strict=True):
            case = {'probe': name, 'format': fmt, 'painted': painted, 'bilinear': bilinear,
                    'rgba': actual, 'expected': expected}
            assert actual == expected, case
            cases.append(case)
    report = {'adapter': dict(adapter.info), 'cases': cases, 'cases_passed': len(cases),
              'scope': 'production pc_hd_sample with synthetic BC3/RGBA8/BGRA8; not full draw/game'}
    (args.work_dir / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
