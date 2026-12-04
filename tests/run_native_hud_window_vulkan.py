#!/usr/bin/env python3
"""Connected HUD material/admission/encoder/WGSL readback on real Vulkan.

The complete shipping HUD adapter, Consumer and window-renderer functions run.
Queue retirement is controlled, and an offscreen pass replaces surface present.
No original GS fallback raster, scene/present flow or live game is claimed.
"""
from pathlib import Path
import argparse
import ctypes
import hashlib
import json
import os
import shlex
import subprocess

from hal_test_support import library_path
from test_native_hud_gpu import prepare_dependencies, scope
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
    hal_library = library_path()
    runtime, gpu = prepare_dependencies(source, work)
    cpp = (gpu / 'gpu.cpp').read_text()
    types = next(line for line in cpp.splitlines() if line.startswith('using WindowReceipts='))
    types += '\n' + scope(cpp, 'struct SurfacePrograms {') + ';\n'
    types += scope(cpp, 'struct WindowLayer {') + ';\n'
    types += scope(cpp, 'struct WindowPicture {') + ';\n'
    window_cpp = cpp[cpp.index('bool create_surface_programs('):]
    functions = [scope(cpp, 'At1HalStringView view(const char *s)'),
                 scope(cpp, 'bool window_fits_drawable('),
                 scope(window_cpp, 'bool create_surface_programs('),
                 scope(window_cpp, 'bool prepare_window_ui_programs('),
                 scope(window_cpp, 'WindowReceipts encode_window_ui('),
                 scope(window_cpp, 'bool draw_window_ui(')]
    (work / 'hud_window_types.inc').write_text(types)
    (work / 'hud_window_functions.inc').write_text('\n'.join(functions))
    shader = gpu / 'window_ui.wgsl'
    paths = [gpu / 'gpu.cpp', gpu / 'at1_hud_gpu.inc', gpu / 'at1_hd_textures.cpp', gpu / 'at1_hd_textures.hpp',
             gpu / 'native_image_ingress.inc', gpu / 'native_image_resources.hpp', gpu / 'native_image_binding.hpp',
             source / 'native/at1_hud_bridge.hpp', source / 'native/at1_hud_canvas.hpp',
             source / 'native/at1_ui_canvas.hpp', source / 'native/at1_window_ui.hpp',
             shader, ROOT / 'tests/native_hud_gpu_cpu.cpp',
             ROOT / 'tests/native_hud_window_vulkan.cpp', ROOT / 'tests/test_native_hud_gpu.py', Path(__file__)]
    hashes = {str(path): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}
    library = work / 'native-hud-window.so'
    includes = [work, source / 'native/hal/include', gpu, source / 'native',
                source / 'upstream/runtime/engine/include', runtime / 'include', runtime / 'src']
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g', '-shared', '-fPIC',
               '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-pthread', '-ffp-contract=off',
               *('-I' + str(path) for path in includes), str(ROOT / 'tests/native_hud_window_vulkan.cpp'),
               str(gpu / 'at1_hd_textures.cpp'), str(hal_library),
               '-Wl,-rpath,' + str(hal_library.parent), '-Wl,--wrap=at1HalDeviceCreateRenderPipeline', '-o', str(library)]
    subprocess.run(command, check=True, timeout=180)
    native = ctypes.CDLL(str(library))
    native.hud_window_begin.argtypes = [ctypes.c_uint, ctypes.c_uint, ctypes.c_char_p, ctypes.c_char_p]
    native.hud_window_begin.restype = ctypes.c_int
    native.hud_window_render.argtypes = [ctypes.c_uint64, *([ctypes.c_int] * 4), ctypes.c_void_p, ctypes.c_size_t]
    native.hud_window_render.restype = ctypes.c_uint64
    native.hud_window_error.restype = ctypes.c_char_p
    native.hud_window_adapter.restype = ctypes.c_char_p
    native.hud_window_format.argtypes = [ctypes.c_bool]
    native.hud_window_format.restype = None
    native.hud_window_end.argtypes = []
    native.hud_window_end.restype = None
    width, height = 2560, 1440
    results = []
    try:
        if native.hud_window_begin(width, height, os.fsencode(shader), os.fsencode(work)) != 1:
            raise RuntimeError(native.hud_window_error().decode())
        adapter = native.hud_window_adapter().decode()
        canvas = json.loads((work / 'reference.json').read_text())
        assert canvas['accepted_source_draws'] == 3 and canvas['fallback_source_draws'] == 1
        wanted = reference(canvas, width, height)
        assert np.count_nonzero(wanted[..., 3]) > 1000, 'source oracle produced no visible native HUD'
        fits = [('wide', (0, 0, width, height), 11, 11),
                ('classic', (320, 0, 1920, 1440), 12, 12),
                ('odd-classic', (320, 0, 1919, 1440), 12, 12),
                ('odd-letterbox', (0, 47, 2560, 1345), 12, 12),
                ('bgra-retained', (320, 0, 1920, 1440), 12, 12),
                ('rgba-retained', (320, 0, 1920, 1440), 12, 12),
                ('unowned', (0, 0, width, height), 13, 0)]
        for name, fit, frame, expected_ticket in fits:
            native.hud_window_format(name == 'bgra-retained')
            actual = np.empty((height, width, 4), dtype=np.uint8)
            ticket = native.hud_window_render(frame, *fit, actual.ctypes.data, actual.nbytes)
            if ticket != expected_ticket:
                raise AssertionError((frame, ticket, native.hud_window_error().decode()))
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
            results.append({'fit':name,'scene_viewport':fit,'source_frame': frame, 'encoded_layer_frame': ticket, 'pixels': width * height,
                            'max_rgba_error': int(error.max()), 'mismatch_pixels': int(mismatch.sum())})
    finally:
        native.hud_window_end()
    if hashes != {str(path): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}:
        raise RuntimeError('production sources changed during connected acceptance')
    report = {'scope': __doc__, 'adapter': adapter, 'backend': 'Vulkan', 'graphics': 'native-vulkan',
              'actual_window_functions_sha256': hashlib.sha256('\n'.join(functions).encode()).hexdigest(),
              'source_sha256': hashes, 'source_draws_admitted': 3, 'source_draws_refused': 1,
              'cases': results, 'pixels_checked': sum(case['pixels'] for case in results)}
    (work / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
