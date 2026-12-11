#!/usr/bin/env python3
"""Compare the native Vulkan HUD and battle-number pixels with CPU references."""
from pathlib import Path
import argparse
import json
import os
import subprocess
from tempfile import TemporaryDirectory

from vulkan_fixture import sdk_root
from native_renderer_build import build_native_renderer
from run_window_ui_vulkan import reference

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    parser.add_argument('--source-root', type=Path, default=ROOT)
    args = parser.parse_args()
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    source = args.source_root.resolve()
    import numpy as np
    binary = build_native_renderer(source, work, 'native_hud_window_vulkan.cpp', sdk_root(),
                                   ['-Wl,--wrap=at1VkCreateDevice', '-Wl,--wrap=at1VkUploadBuffer'])
    width, height = 2560, 1440
    fits = [('wide', (0, 0, width, height), 11, 11),
                ('classic', (320, 0, 1920, 1440), 12, 12),
                ('odd-classic', (320, 0, 1919, 1440), 12, 12),
                ('odd-letterbox', (0, 47, 2560, 1345), 12, 12),
                ('bgra-retained', (320, 0, 1920, 1440), 12, 12),
                ('rgba-retained', (320, 0, 1920, 1440), 12, 12),
                ('unowned', (0, 0, width, height), 13, 0)]
    requests = ''.join(f'{frame} {x} {y} {w} {h} {int(name == "bgra-retained")}\n'
                       for name, (x, y, w, h), frame, _ in fits)
    results = []
    with TemporaryDirectory(dir=work) as temporary:
        frames = Path(temporary)
        env = {**os.environ, 'AT1_TEST_SOFTWARE_ADAPTER': '1', 'PS2_SCALE': '1',
               'XDG_RUNTIME_DIR': str(frames)}
        subprocess.run([binary, frames], input=requests, text=True, env=env, check=True, timeout=150)
        subprocess.run([binary, "--battle-numbers"], env=env, check=True, timeout=90)
        subprocess.run([binary, "--hud-upload-demand"], env=env, check=True, timeout=90)
        for boundary in ('--loss-on-idle', '--loss-on-resize'):
            lost = subprocess.run([binary, boundary], text=True, capture_output=True, env=env, timeout=60)
            if lost.returncode != 1 or 'fixture driver loss' not in lost.stderr or 'terminal device loss' not in lost.stderr:
                raise AssertionError((boundary, lost.returncode, lost.stderr))
        adapter = (frames / 'adapter.txt').read_text()
        canvas = json.loads((frames / 'reference.json').read_text())
        wanted = reference(canvas, width, height)
        assert np.count_nonzero(wanted[..., 3]) > 1000, 'source oracle produced no visible native HUD'
        tickets = [int(value) for value in (frames / 'tickets.txt').read_text().splitlines()]
        assert tickets == [expected for _, _, _, expected in fits], tickets
        for index, (name, fit, frame, expected_ticket) in enumerate(fits):
            actual = np.fromfile(frames / f'{index}.rgba', dtype=np.uint8).reshape(height, width, 4)
            x, y, fw, fh = fit
            if not expected_ticket:
                expected_pixels = np.zeros_like(wanted)
            elif (fw, fh) == (width, height):
                expected_pixels = wanted
            elif fh == height:
                # Independent pixel-space oracle for integer pillarbox shifts.
                shift = width - (x + fw)
                expected_pixels = np.zeros_like(wanted)
                expected_pixels[:, :width-shift] = wanted[:, shift:]
                expected_pixels[:, :x] = 0
                expected_pixels[:, x+fw:] = 0
                assert np.count_nonzero(expected_pixels[..., 3]) == np.count_nonzero(wanted[..., 3])
                # Old full-window anchor lands the indicator in the black bar.
                assert np.count_nonzero(wanted[int(385*height/448):, x+fw:, 3]) > 0
            else:
                # Project the source bounds with an independent affine before
                # the regular CPU footprint/texel sampler sees them.
                sx, sy = width/canvas['logical'][0], height/canvas['logical'][1]
                factor = fh/height
                shifted = dict(canvas)
                shifted['draws'] = [dict(d, bounds=[
                    ((x+fw)+(d['bounds'][i]*sx-width)*factor)/sx if i%2==0 else
                    (y+d['bounds'][i]*sy*factor)/sy for i in range(4)]) for d in canvas['draws']]
                expected_pixels = reference(shifted, width, height)
                expected_pixels[:y] = 0
                expected_pixels[y+fh:] = 0
            error = np.abs(actual.astype(np.int16) - expected_pixels.astype(np.int16))
            mismatch = np.max(error, axis=2) > 2
            if np.any(mismatch):
                y, x = np.nonzero(mismatch)
                details = [{'xy': [int(px), int(py)], 'actual': actual[py, px].tolist(),
                            'expected': expected_pixels[py, px].tolist()} for px, py in zip(x[:8], y[:8])]
                raise AssertionError((name, frame, int(error.max()), int(mismatch.sum()), details))
            results.append({'fit':name,'scene_viewport':fit,'source_frame': frame, 'encoded_layer_frame': expected_ticket, 'pixels': width * height,
                            'max_rgba_error': int(error.max()), 'mismatch_pixels': int(mismatch.sum())})
    report = {'scope': __doc__, 'adapter': adapter, 'backend': 'Vulkan', 'graphics': 'native-vulkan',
              'cases': results, 'pixels_checked': sum(case['pixels'] for case in results)}
    (work / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
