#!/usr/bin/env python3
"""Read the actual native Vulkan swap-chain image on a non-input Win32 desktop."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import argparse
import json
import os
import subprocess

import numpy as np
from PIL import Image

from native_fixture_build import runtime_core
from vulkan_test_support import COMPILER, VULKAN, require_windows_fixture, sha, windows_env, winpath

ROOT = Path(__file__).resolve().parents[3]
RUNTIME = ROOT / 'upstream/runtime/runtime'
CORE = runtime_core()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    args = parser.parse_args()
    powershell = require_windows_fixture()
    obj, out = (Path(os.environ[key]) for key in ('AGENT_OBJ_DIR', 'AGENT_OUT_DIR'))
    binary, fixture = obj / 'present-capture.exe', Path(__file__).with_name('present_capture_vulkan.cpp')
    renderer = RUNTIME / 'src/render/gpu'
    private_launch = ROOT / 'tools/windows_private_launch.ps1'
    files = [CORE / 'runtime/src/render/gpu/present_capture.hpp', *sorted((renderer / 'display').glob('*.cpp')),
             *sorted((renderer / 'display').glob('*.hpp'))]
    files += sorted((CORE / 'engine/vulkan/shaders').glob('blit*'))
    files += [RUNTIME / 'include/ps2/native_video.hpp', CORE / 'runtime/include/ps2/presentation_blit.hpp',
              CORE / 'runtime/include/ps2/video_geometry.hpp',
              *sorted((CORE / 'runtime/src/render/gpu').glob('surface_*.hpp')),
              CORE / 'runtime/src/render/gpu/display_device.hpp',
              CORE / 'runtime/src/render/gpu/visual_scene_output.hpp',
              CORE / 'runtime/include/ps2/os.hpp',
              CORE / 'runtime/include/ps2/camera_projection.hpp', ROOT / 'native/at1_camera_projection.hpp', VULKAN / 'include/at1/vulkan.h',
              VULKAN / 'lib/at1_vulkan.dll', VULKAN / 'lib/libat1_vulkan.dll.a',
              fixture, Path(__file__), private_launch]
    binding = {str(p.relative_to(ROOT) if p.is_relative_to(ROOT) else p): sha(p) for p in files}
    env = windows_env(obj)
    subprocess.run([str(COMPILER), '-std=c++20', '-O2', '-static-libgcc', '-static-libstdc++',
                    '-Wall', '-Wextra', '-Werror', '-I' + winpath(CORE / 'runtime/src'), '-I' + winpath(RUNTIME / 'include'),
                    '-I' + winpath(CORE / 'runtime/include'), '-I' + winpath(ROOT / 'native'),
                    '-I' + winpath(VULKAN / 'include'),
                    winpath(fixture), winpath(VULKAN / 'lib/libat1_vulkan.dll.a'),
                    '-luser32', '-o', winpath(binary)], check=True, env=env, timeout=120)
    def win(path):
        return winpath(path).replace('/', '\\')

    report = {'scope': 'synthetic GS pixels, production blit and native drawable capture; no game, input or physical scanout',
              'input_sha256': binding, 'cases': []}
    for width, height in ((2560, 1440), (641, 360)):
        run = obj / f'{width}x{height}'
        run.mkdir()
        log, cfg = run / 'native.log', run / 'launch.json'
        sentinel = b'original capture; do not overwrite'
        (run / 'present_00045.ppm').write_bytes(sentinel)
        command = [win(binary), str(width), str(height)]
        # Set PATH for exactly this fixture process; the Windows dir is needed
        # both to find native system DLLs and to load the system Vulkan loader.
        native_path = win(VULKAN / 'lib') + r';C:\Windows\System32;C:\Windows'
        cfg.write_text(json.dumps({'executable': win(binary), 'command_line': subprocess.list2cmdline(command),
                                   'cwd': win(run), 'log': win(log), 'timeout_seconds': 30,
                                   'environment': {'PATH': native_path, 'PS2_PRESENT_CAPTURE_FRAMES': '45,43,42,42',
                                                   'PS2_PRESENT_CAPTURE_DIR': win(run)}}))
        proc = subprocess.run([powershell, '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File',
                               win(private_launch), '-Config', win(cfg)],
                              env=env, capture_output=True, text=True, errors='replace', timeout=45)
        native = log.read_text(errors='replace') if log.exists() else ''
        print(proc.stdout + proc.stderr + native, flush=True)
        assert proc.returncode == 0, 'native private-desktop launch/capture failed'
        status = json.loads(proc.stdout)
        assert status['desktop'].startswith('WinSta0\\ArTonelico_') and status['child_exit_code'] == 0
        assert f'PASS vulkan drawable={width}x{height} api_errors=0' in native
        assert native.count('frame 42: saved') == 1 and 'frame 43: native present rejected' in native
        assert 'surface lacks VK_IMAGE_USAGE_TRANSFER_SRC_BIT' in native and 'frame 45: readback/write failed' in native
        assert sorted(p.name for p in run.glob('*.ppm')) == ['present_00042.ppm', 'present_00045.ppm']
        assert (run / 'present_00045.ppm').read_bytes() == sentinel
        path = run / 'present_00042.ppm'
        vp_width = height * 4 // 3
        vp_x = (width - vp_width) // 2
        header = (f'P6\n# native-vulkan-drawable source_frame=42 source=2560x1792 viewport={vp_x},0,{vp_width},{height} blit_flags=0x0\n'
                  f'{width} {height}\n255\n').encode()
        body = path.read_bytes()
        assert body.startswith(header)
        rgba = np.frombuffer(body[len(header):], dtype=np.uint8).reshape(height, width, 3)
        expected = np.zeros((height, width, 3), dtype=np.uint8)
        expected[:, vp_x:vp_x + vp_width] = (20, 166, 40)
        expected[6:15, 4:15] = (232, 23, 45)
        assert np.array_equal(rgba, expected), 'wrong pixel, bars, marker, row stride, channel order, or orientation'
        if width == 2560:
            Image.fromarray(rgba).save(out / 'present-capture-vulkan-qhd.png')
        report['cases'].append({'backend': 'vulkan', 'native_drawable': [width, height], 'raw_gs': [2560, 1792],
                                'viewport': [vp_x, 0, vp_width, height], 'matched_pixels': width * height,
                                'ppm_sha256': sha(path), 'native_log': native.splitlines(), 'launch': status})
    (out / 'present-capture.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
