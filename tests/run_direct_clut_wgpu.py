#!/usr/bin/env python3
"""Check direct-color submission or locale CLUT slot reuse on offscreen Vulkan."""
import argparse
import os
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory
from run_pc_scene_wgpu import ROOT, R, G, painter_sources


def write_locale_fixture(locale):
    """Activate the production locale-only path, without retail textures."""
    # Minimal DDS RGBA8, one texel. Production configuration indexes this
    # valid key; none of the draws in this fixture needs that replacement.
    header = bytearray(128)
    header[:4] = b'DDS '
    for offset, value in ((4, 124), (8, 0x100f), (12, 1), (16, 1), (20, 4), (76, 32), (80, 0x41),
                          (88, 32), (92, 0xff), (96, 0xff00), (100, 0xff0000), (104, 0xff000000), (108, 0x1000)):
        struct.pack_into('<I', header, offset, value)
    (locale / '0000000000000001-00000000.dds').write_bytes(header + b'\x10\x20\x30\x80')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--locale-reuse', action='store_true', help='compare the locale fast path with its observer control')
    mode.add_argument('--native-latch', action='store_true', help='compare historical native latch reuse with ordered original loads')
    args = parser.parse_args()
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT', '/home/xipong/agent-work-main/toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
    library = sdk / 'lib/libwgpu_native.so'
    exe = obj / 'direct-clut'
    engine = R.parent / 'engine'
    sources = [*painter_sources(obj), G/'authored_painter.cpp',
               *(engine/name for name in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp', 'wgpu_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp'))]
    command = [os.environ.get('CXX','clang++'), '-std=c++20','-O1','-ffp-contract=off','-DPS2_GPU',
               '-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-pthread',
               *['-I'+str(p) for p in (R/'src',R/'include',engine/'include',ROOT/'native',sdk/'include')],
               *map(str,sources), str(library), '-Wl,-rpath,'+str(library.parent), '-o',str(exe)]
    subprocess.run(command, check=True, timeout=240)
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj/'cache'), PS2_GPU_BACKEND='vulkan',
               PS2_GPU_FALLBACK='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', PS2_SCALE='1')
    if not args.locale_reuse:
        subprocess.run([str(exe), '--native-clut' if args.native_latch else '--direct-clut', '100', str(obj/'unused')],
                       env=env, check=True, timeout=200)
        return
    # Not AT1_CLUT_BATCH_REFERENCE: that flag would also alter batch, Z and
    # wave handling. Both legs keep the same diagnostic submit policy; only
    # the observer leg retains the redundant locale loads.
    env.pop('AT1_CLUT_BATCH_REFERENCE', None)
    env.pop('AT1_CLUT_SUBMIT_LOADS_QA', None)
    with TemporaryDirectory(prefix='locale-clut-fixture-', dir=obj) as temp:
        write_locale_fixture(Path(temp))
        env.update(PS2_HITCH_LOG='50', PS2_AT1_TEXTURE_LOCALE_ROOT=temp)
        for observer in (True, False):
            label = 'control' if observer else 'reuse'
            proc = subprocess.run([str(exe), '--locale-clut-reuse', '100', label],
                                  env=env | {'PS2_CLUT_OBSERVE_REUSE': '1' if observer else '0'},
                                  text=True, capture_output=True, timeout=200)
            (obj / f'locale-clut-{label}.log').write_text(proc.stdout + proc.stderr)
            print(proc.stdout, end='', flush=True)
            proc.check_returncode()
            if f'PASS locale CLUT {label}:' not in proc.stdout:
                raise RuntimeError(f'{label}: locale CLUT fixture did not complete')


if __name__ == '__main__':
    main()
