"""Read back the live PC-scene HD sampler, without game data or a window."""
import argparse
import json
from pathlib import Path
import struct

from vulkan_texture_probes import BACKENDS, dispatch, probe_input, replacement_setup, words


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
        setups = replacement_setup(size, size, fmt | (256 if painted else 0))
        setups[7] = ((1 << 24) | (1 << 26)) if clamp else 0
        probe_args = b''.join(struct.pack('<I2f', bilinear, *uv) for _, uv, bilinear, _ in probes)
        inputs.append(probe_input(words(*setups) + probe_args, words(0), fmt, size, size,
                                  words(*payload), len(probes), len(probes)))
        cases.extend({'probe': name, 'format': fmt, 'painted': painted, 'bilinear': bilinear,
                      'expected': expected} for name, _, bilinear, expected in probes)

    # Repeat over a 2x2 source at both power-of-two and odd HD scales.
    # An alpha gate forces exact taps even on a full hardware-repeat view.
    quadrants = (0x00102030, 0x40405060, 0x80708090, 0xffa0b0c0)
    repeat = (
        ('negative_x', (-0.25, 0.25), False, quadrants[1]),
        ('negative_xy', (-2.25, -2.25), False, quadrants[3]),
        ('negative_seam', (-2.0, 0.5), True, 0x20283848),
        ('negative_corner', (-2.0, -2.0), True, 0x70586878),
    )
    for scale in (2, 3):
        side = 2 * scale
        payload = [quadrants[2 * (y // scale) + x // scale] for y in range(side) for x in range(side)]
        setups = replacement_setup(2, 2, 4, scale)
        setups[0], setups[7] = 64 | 2 | 8192, 5
        probes = b''.join(struct.pack('<I2f', linear, *uv) for _, uv, linear, _ in repeat)
        inputs.append(probe_input(words(*setups) + probes, words(0), 4, side, side,
                                  words(*payload), len(repeat), len(repeat)))
        cases.extend({'probe': name, 'format': 4, 'scale': scale, 'painted': False,
                      'bilinear': linear, 'exact': True, 'expected': expected}
                     for name, _, linear, expected in repeat)

    # A sprite owns source cells [1,3) on each axis. Every HD texel has
    # a distinct colour, so clamping at the original 1.5 / 2.5 centres
    # instead of the scaled outermost centres also fails this check.
    def colour(x, y):
        return 0x80000000 | round(10*x) | (round(10*y) << 8)

    for scale in (2, 3):
        side = 4 * scale
        payload = [colour(x, y) for y in range(side) for x in range(side)]
        for bias in (0, 4):
            for exact in (False, True):
                setups = replacement_setup(4, 4, 4, scale)
                setups[0] = 2 | 16 | 8192 | 16384 | (64 if exact else 0)
                setups[7] = 5 if exact else 0
                setups[25] = 4
                setups[27] = (1 + bias) | ((2 + bias) << 16)
                setups[28] = 1 | (2 << 16)
                last = 3 * scale - 1
                checks = (
                    ('first_corner', .875, .875, colour(scale, scale)),
                    ('last_corner', 3.25, 3.25, colour(last, last)),
                    ('opposite_edges', .75, 3., colour(scale, last)),
                    ('interior_detail', 1+1/scale, 3-1/scale, colour(scale+.5, last-.5)),
                )
                probes = b''.join(struct.pack('<I2f', True, u+bias, v) for _, u, v, _ in checks)
                inputs.append(probe_input(words(*setups) + probes, words(0), 4, side, side,
                                          words(*payload), len(checks), len(checks)))
                cases.extend({'probe': name, 'format': 4, 'scale': scale, 'bias': bias, 'painted': False,
                              'bilinear': True, 'exact': exact, 'expected': expected}
                             for name, _, _, expected in checks)

    # A BC3 hardware interpolant between 128 and 127 may round upward.
    # Coverage and PABE require the integer decoded alpha of 127 even then.
    alpha_bits = 128 | (127 << 8) | sum(2 << (16 + 3*i) for i in range(16))
    alpha_edge = words(alpha_bits & 0xffffffff, alpha_bits >> 32, 0x07e0f800, 0)
    for flags, label in ((64, 'alpha_test'), (8 | 1024, 'pabe')):
        setups = replacement_setup(4, 4, 3)
        setups[0] = flags | 2 | 8192  # TME + TCC consume the texture alpha.
        setups[7] = 5
        probe_args = struct.pack('<I2f', True, 1.75, 1.75)
        inputs.append(probe_input(words(*setups) + probe_args, words(0), 3, 4, 4, alpha_edge, 1, 1))
        cases.append({'probe': label, 'format': 3, 'painted': False, 'bilinear': True, 'exact': True,
                      'expected': 0x7f0000ff})
    adapter, readback = dispatch(args.work_dir, args.backend, 'style_probe', inputs)
    for case, (actual,) in zip(cases, struct.iter_unpack('<I', readback), strict=True):
        case['rgba'] = actual
        expected = case['expected']
        tolerance = int(case['bilinear'] and not case['painted'] and not case.get('exact'))
        if any(abs(((actual >> bit) & 255) - ((expected >> bit) & 255)) > tolerance
               for bit in (0, 8, 16, 24)):
            raise AssertionError(case)
    report = {'adapter': adapter, 'cases': cases, 'cases_passed': len(cases),
              'scope': 'production pc_hd_sample compute readback with synthetic BC3/RGBA8/BGRA8'}
    report_path.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
