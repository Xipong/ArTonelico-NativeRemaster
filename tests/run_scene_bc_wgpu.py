"""Compare the live BC1/2/3 and RGBA8 sampler to an integer pixel oracle."""
import argparse
import json
from pathlib import Path
import random

from hal_texture_probes import BACKENDS, dispatch, probe_input, words


PROBE = '''
@group(1) @binding(3) var<storage, read_write> texture_probe_result: array<u32>;
@compute @workgroup_size(64)
fn bc_probe(@builtin(global_invocation_id) id: vec3u) {
    let w = setups[53u];
    let h = setups[54u];
    if id.x >= w * h { return; }
    let uv=vec2f(f32(id.x%w)+0.5,f32(id.x/w)+0.5);
    let c=vec4u(pc_hd_sample(0u,uv,(setups[0u]&F_BILINEAR)!=0u,vec4f(0.0)));
    texture_probe_result[id.x] = c.x | (c.y << 8u) | (c.z << 16u) | (c.w << 24u);
}
'''


def rgb565(word):
    red, green, blue = (word >> 11) & 31, (word >> 5) & 63, word & 31
    return [(red << 3) | (red >> 2), (green << 2) | (green >> 4), (blue << 3) | (blue >> 2)]


def oracle(block, fmt, texel):
    if fmt == 4:
        return block
    offset = 0 if fmt == 1 else 8
    a = int.from_bytes(block[offset:offset + 2], 'little')
    b = int.from_bytes(block[offset + 2:offset + 4], 'little')
    index = (int.from_bytes(block[offset + 4:offset + 8], 'little') >> (2 * texel)) & 3
    low, high = rgb565(a), rgb565(b)
    colors = [low, high, [(2 * x + y) // 3 for x, y in zip(low, high)],
              [(x + 2 * y) // 3 for x, y in zip(low, high)]]
    alpha = 255
    if fmt == 1 and a <= b:
        colors[2] = [(x + y) // 2 for x, y in zip(low, high)]
        colors[3] = [0, 0, 0]
        if index == 3:
            alpha = 0
    if fmt == 2:
        alpha = ((int.from_bytes(block[:8], 'little') >> (4 * texel)) & 15) * 17
    if fmt == 3:
        a0, a1 = block[:2]
        alpha_index = (int.from_bytes(block[2:8], 'little') >> (3 * texel)) & 7
        if a0 > a1:
            table = [a0, a1] + [(a0 * (8 - i) + a1 * (i - 1)) // 7 for i in range(2, 8)]
        else:
            table = [a0, a1] + [(a0 * (6 - i) + a1 * (i - 1)) // 5 for i in range(2, 6)] + [0, 255]
        alpha = table[alpha_index]
    return bytes([*colors[index], alpha])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--backend', choices=BACKENDS, default='vulkan')
    args = parser.parse_args()
    args.out.unlink(missing_ok=True)
    rng = random.Random(927)
    inputs = []
    cases = []
    expected_pixels = []
    for fmt, block_bytes in ((1, 8), (2, 16), (3, 16), (4, 4)):
        for w, h in ((4, 4), (5, 7), (8, 8)):
            blocks_across = (w + 3) // 4
            count = w * h if fmt == 4 else blocks_across * ((h + 3) // 4)
            for variant in range(8):
                blocks = [bytes(rng.randrange(256) for _ in range(block_bytes)) for _ in range(count)]
                # Guarantee transparent BC1 and both BC3 tables, with every alpha index.
                if fmt == 1:
                    blocks[0] = bytes([0, 0, 255, 255, 255, 255, 255, 255])
                if fmt == 3:
                    selectors = sum((p % 8) << (p * 3) for p in range(16)).to_bytes(6, 'little')
                    endpoints = bytes([32, 128] if variant % 2 else [128, 32])
                    blocks[0] = endpoints + selectors + blocks[0][8:]
                setup = [0] * 60
                setup[7] = (1 << 24) | (1 << 26)
                setup[15] = (w - 1).bit_length() | ((h - 1).bit_length() << 8)
                setup[41] = 1 << 19
                setup[52:60] = [0, w, h, 0, 0, w, h, fmt]
                inputs.append(probe_input(words(*setup), words(0), fmt, w, h, b''.join(blocks),
                                          w * h, (w * h + 63) // 64))
                cases.append((fmt, w, h, variant))
                expected = bytearray()
                for y in range(h):
                    for x in range(w):
                        index = y * w + x if fmt == 4 else (y // 4) * blocks_across + x // 4
                        expected.extend(oracle(blocks[index], fmt, (y % 4) * 4 + x % 4))
                expected_pixels.append(expected)
    work_dir = args.out.parent / (args.out.stem + '-work')
    adapter, actual = dispatch(work_dir, args.backend, 'bc_probe', PROBE, inputs)
    offset = 0
    maximum_delta = 0
    for case, expected in zip(cases, expected_pixels, strict=True):
        end = offset + len(expected)
        deltas = [abs(a - b) for a, b in zip(actual[offset:end], expected, strict=True)]
        maximum_delta = max(maximum_delta, max(deltas))
        # Fixed-function BC interpolation may round intermediate color or
        # alpha entries differently. Exact RGBA and transparent BC1 stay exact.
        tolerance = int(case[0] <= 3)
        if max(deltas) > tolerance:
            raise AssertionError(f'BC/RGBA mismatch {case}, max channel error {max(deltas)}')
        if case[0] == 1 and any((a == 0) != (b == 0) for a, b in
                                zip(actual[offset+3:end:4], expected[3::4], strict=True)):
            raise AssertionError(f'BC1 transparency mismatch {case}')
        offset = end
    if offset != len(actual):
        raise AssertionError('unexpected additional BC/RGBA pixels')
    args.out.write_text(json.dumps({'adapter': adapter, 'cases': len(cases), 'maximum_delta': maximum_delta,
                                   'scope': 'sampled native BC1/2/3 and uncompressed RGBA8 GPU readback'}, indent=2) + '\n')
    print(f'PASS {len(cases)} BC/RGBA cases on {adapter["name"]}')


if __name__ == '__main__':
    main()
