"""Read back the live PC-scene HD sampler, without game data or a window."""
import argparse
import json
from pathlib import Path
import struct


from hal_texture_probes import BACKENDS, dispatch, probe_input, words


PROBE = '''
@group(1) @binding(3) var<storage, read_write> texture_probe_result: array<u32>;
@compute @workgroup_size(1)
fn style_probe(@builtin(global_invocation_id) gid: vec3u) {
    let at = 60u + gid.x * 3u;
    let uv = vec2f(bitcast<f32>(setups[at + 1u]), bitcast<f32>(setups[at + 2u]));
    let p = vec4u(pc_hd_sample(0u, uv, setups[at] != 0u, vec4f(0.0)));
    texture_probe_result[gid.x] = p.x | (p.y << 8u) | (p.z << 16u) | (p.w << 24u);
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    parser.add_argument('--backend', choices=BACKENDS, default='vulkan')
    args = parser.parse_args()
    args.work_dir.mkdir(parents=True, exist_ok=True)
    report_path = args.work_dir / 'report.json'
    report_path.unlink(missing_ok=True)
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
    inputs = []
    for fmt, payload, size_exp, clamp, painted, probes in fixtures:
        size = 1 << size_exp
        setups = [0] * 60
        setups[7] = ((1 << 24) | (1 << 26)) if clamp else 0
        setups[15] = size_exp | (size_exp << 8)
        setups[52:60] = [0, size, size, 0, 0, size, size, fmt | (256 if painted else 0)]
        probe_args = b''.join(struct.pack('<I2f', bilinear, *uv) for _, uv, bilinear, _ in probes)
        sources = (False, True) if fmt == 4 else (True,)
        for sampled in sources:
            setups[41] = int(sampled) << 19
            arena = words(0) if sampled else words(*payload)
            inputs.append(probe_input(words(*setups) + probe_args, arena, fmt, size, size,
                                      words(*payload), len(probes), len(probes)))
            cases.extend({'probe': name, 'format': fmt, 'painted': painted, 'bilinear': bilinear,
                          'sampled': sampled, 'expected': expected} for name, _, bilinear, expected in probes)
    # A BC3 hardware interpolant between 128 and 127 may round upward.
    # Coverage and PABE require the integer decoded alpha of 127 even then.
    alpha_bits = 128 | (127 << 8) | sum(2 << (16 + 3*i) for i in range(16))
    alpha_edge = words(alpha_bits & 0xffffffff, alpha_bits >> 32, 0x07e0f800, 0)
    for flags, label in ((64, 'alpha_test'), (8 | 1024, 'pabe')):
        setups = [0] * 60
        setups[0], setups[7], setups[15], setups[41] = flags, 5, 2 | (2 << 8), 1 << 19
        setups[52:60] = [0, 4, 4, 0, 0, 4, 4, 3]
        probe_args = struct.pack('<I2f', True, 1.75, 1.75)
        inputs.append(probe_input(words(*setups) + probe_args, words(0), 3, 4, 4, alpha_edge, 1, 1))
        cases.append({'probe': label, 'format': 3, 'painted': False, 'bilinear': True, 'exact': True,
                      'sampled': True, 'expected': 0x7f0000ff})
    adapter, readback = dispatch(args.work_dir, args.backend, 'style_probe', PROBE, inputs)
    for case, (actual,) in zip(cases, struct.iter_unpack('<I', readback), strict=True):
        case['rgba'] = actual
        expected = case['expected']
        tolerance = int(case['bilinear'] and case['sampled'] and not case['painted'] and not case.get('exact'))
        if any(abs(((actual >> bit) & 255) - ((expected >> bit) & 255)) > tolerance
               for bit in (0, 8, 16, 24)):
            raise AssertionError(case)
    report = {'adapter': adapter, 'cases': cases, 'cases_passed': len(cases),
              'scope': 'production pc_hd_sample compute readback with synthetic BC3/RGBA8/BGRA8'}
    report_path.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
