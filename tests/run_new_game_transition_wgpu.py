#!/usr/bin/env python3
"""Offscreen production GS/GIF/CT24 differential, using the shared Linux SDK."""
from argparse import ArgumentParser
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
from zipfile import ZipFile

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
R = ROOT / 'upstream/runtime/runtime'
G = R / 'src/gs/gpu'
ENGINE = R.parent / 'engine'


def main():
    ap = ArgumentParser(description=__doc__)
    ap.add_argument('--linux-library', required=True, type=Path)
    args = ap.parse_args()
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    out = Path(os.environ['AGENT_OUT_DIR'])
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    env.update(PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1', PS2_GPU_SUBMIT_THREAD='0',
               PS2_TILE_THREAD='0', XDG_RUNTIME_DIR=str(obj))
    bounds = obj / 'boundaries.cpp'
    lines = (ROOT / 'tests/tim1_gs_gpu_boundaries.cpp').read_text().split('// Experimental hardware raster route')[0].splitlines()
    bounds.write_text('\n'.join(s for s in lines if not s.startswith('namespace ps2::gif {')) + '\n'
                      'namespace ps2 { unsigned video_options(){return 0;} '
                      'namespace hitch { double thread_cpu_ms(){return 0;} } }\n')
    shaders = obj / 'shaders.cpp'
    symbols = [('kHwShader', 'hwdraw.wgsl'), ('kGsShader', 'gs.wgsl'), ('kBlitShader', 'blit.wgsl'),
               ('kWindowUiShader', 'window_ui.wgsl')]
    shaders.write_text('\n'.join(f'extern const char {sym}[]=R"SHADER({(G/file).read_text()})SHADER";'
                                 for sym, file in symbols))
    library = args.linux_library.resolve(strict=True)
    compiler = os.environ.get('CXX', 'c++')
    sources = [ROOT / 'tests/new_game_transition_wgpu.cpp', bounds, shaders, R / 'src/gs/gif.cpp', R / 'src/os.cpp']
    sources += [G / (name+'.cpp') for name in ('hwdraw', 'hwstat', 'tiles', 'at1_hd_textures', 'authored_painter')]
    sources += [ENGINE / (name+'.cpp') for name in (
        'wgpu_scene', 'material_pipeline', 'texture_resource_manager',
        'wgpu_effect', 'scene_renderer', 'effect_wave', 'hse_geometry', 'scene_motion', 'wgpu_scene_playback', 'motion_presenter')]
    flags = [compiler, '-DPS2_GPU', '-std=c++20', '-O0', '-ffp-contract=off', '-ffunction-sections', '-fdata-sections',
             *['-I'+str(p) for p in (R/'src', R/'include', ENGINE/'include', ROOT/'native',
                                    ROOT/'tests/vendor/wgpu-native/include')]]

    def compile_one(src):
        target = obj / (src.stem+'.o')
        subprocess.run([*flags, '-c', str(src), '-o', str(target)], check=True, env=env, timeout=180)
        return str(target)

    with ThreadPoolExecutor(max_workers=4) as pool:
        objects = list(pool.map(compile_one, sources))
    exe = obj / 'new-game-wgpu'
    subprocess.run([compiler, *objects, str(library), '-pthread', '-Wl,-rpath,'+str(library.parent),
                    '-Wl,--gc-sections', '-o', str(exe)], check=True, env=env, timeout=120)
    proc = subprocess.run([str(exe), str(obj), '1'], env=env, text=True, capture_output=True, timeout=120)
    print(proc.stdout + proc.stderr, flush=True)
    assert proc.returncode == 0 and proc.stdout.count('PASS bank=') == 2 and 'Validation Error' not in proc.stderr
    assert proc.stderr.count('result=whole-ct24') == 2
    for mode in ('1', 'unclamped'):
        control = subprocess.run([str(exe), str(obj), '1', 'original'],
                                 env={**env, 'PS2_AT1_TITLE_ORIGINAL': mode},
                                 text=True, capture_output=True, timeout=120)
        print(control.stdout + control.stderr, flush=True)
        assert control.returncode == 0 and control.stdout.count('PASS original control bank=') == 2
        assert 'Validation Error' not in control.stderr and 'result=whole-ct24' not in control.stderr
    with ZipFile(out/'new-game-transition-1x-ab.zip', 'w') as archive:
        for page in (0, 140):
            for mode in ('original', 'whole'):
                name = f'page-{page}-{mode}'
                with Image.open(obj/(name+'.ppm')) as image:
                    assert image.size == (640, 448) and image.mode == 'RGB'
                    image.save(obj/(name+'.png'), optimize=True)
                archive.write(obj/(name+'.png'), name+'.png')
        archive.writestr('README.txt', 'Synthetic RGB24, page switch after tile 560. Original 1120 IMAGE tiles vs one IMAGE.\n'
                       '640x448, no resize, before separate fade. Both sides read back from production wgpu.\n'
                       'This is not a title/gameplay capture and does not substitute for visual review.\n')


if __name__ == '__main__':
    main()
