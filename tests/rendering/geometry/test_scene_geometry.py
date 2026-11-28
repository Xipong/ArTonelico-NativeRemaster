"""Retail AOT writer -> live pre-GIF typed mesh; no desktop or global build."""
import hashlib
import os
from pathlib import Path
import shlex
import subprocess

import pytest

from test_native_scene_side_clip import ROOT, RT, generate_slice
from at1_lzr import decompress_lzr  # pyright: ignore[reportMissingImports]
import instrument_scene_geometry_units as geometry  # pyright: ignore[reportMissingImports]


def test_retail_scene_geometry(tmp_path):
    generated = os.getenv('AT1_WIDE_GENERATED') or os.getenv('AT1_GENERATED')
    rpk = os.getenv('AT1_SCENE_RPK')
    elf = Path(os.getenv('AT1_ELF', ROOT/'game-data/boot.elf'))
    if not generated or not rpk or not elf.is_file():
        pytest.skip('requires original AOT, retail ELF and AT1_SCENE_RPK')
        return
    geometry.authenticate_elf(elf.read_bytes())
    seed = Path(generated)
    emitted = {}
    for name in geometry.UNITS:
        old = (seed/name).read_text('ascii')
        new = geometry.instrument_unit(name, old)
        restored = new.removeprefix('#include "at1_scene_geometry.hpp"\n')
        for pc, addition in geometry.HOOKS[name].items():
            label = f'L_{pc:08X}:\n'
            restored = restored.replace(addition+label if pc==0x15B7D4 else label+addition, label, 1)
        assert restored == old
        hook = next(iter(geometry.HOOKS[name]))
        label = f'L_{hook:08X}:\n'
        with pytest.raises(ValueError, match='writer drift'):
            geometry.instrument_unit(name, old.replace(label, label+'    /* drift */\n', 1))
        emitted[name] = new
    # The original wrapper, clipper and packet writer execute. Callers just
    # outside this slice supply already prepared matrices/style, as in retail.
    unit15 = (seed/'unit_0015.cpp').read_text('ascii')
    fixture = [generate_slice('0015', emitted[geometry.EMITTER], [(0x154e90,0x155170), (0x157960,0x157d28)]),
               generate_slice('0015', unit15, [(0x157960,0x157d28)], name='original_unit_0015'),
               generate_slice('0016', emitted[geometry.UNIT], [(0x15884c,0x158b58), (0x15b730,0x15b7f8)], stubs=[
                   'case 67u: case 115u: case 151u: return finish_list_setup(c,entry);\n']),
               generate_slice('0090', (seed/'unit_0090.cpp').read_text('ascii'), [(0x341cd8,0x341d00)]),
               generate_slice('0001', (seed/'unit_0001.cpp').read_text('ascii'), [(0x10694c,0x106a0c)]),
               generate_slice('0003', (seed/'unit_0003.cpp').read_text('ascii'), [(0x10d908,0x10d980), (0x10e194,0x10e264)])]
    (tmp_path/'scene_side_clip.inc').write_text(''.join(fixture))
    with Path(rpk).open('rb') as src:
        src.seek(1234065408)
        image = decompress_lzr(src.read(11373), maximum_size=1<<20)
    assert hashlib.sha256(image).hexdigest() == '7e2d041c451a1091bec3d5c82be4d003819079e5b4917a5db6321b9ff0931ae9'
    tim = tmp_path/'retail.tim'
    tim.write_bytes(image)
    binary = tmp_path/'scene-geometry'
    cxx = shlex.split(os.getenv('AT1_VISIBILITY_CXX', 'g++'))
    flags, sources, child_env = [], [], dict(os.environ, AT1_ENABLE_SCENE_GEOMETRY='1', AT1_RENDER_TAIL_TRACE='11:11')
    if sdk := os.getenv('AT1_LINUX_WGPU_ROOT'):
        sdk = Path(sdk).resolve()
        engine = ROOT/'upstream/runtime/engine'
        lib = (sdk/'lib/libwgpu_native.so').resolve(strict=True)
        runtime = tmp_path/'runtime'
        runtime.mkdir(mode=0o700)
        child_env.update(XDG_RUNTIME_DIR=str(runtime), XDG_CACHE_HOME=str(tmp_path/'cache'))
        flags = ['-DAT1_SCENE_GEOMETRY_WGPU', '-I'+str(sdk/'include'), '-I'+str(engine/'include')]
        sources = [*(str(engine/(name+'.cpp')) for name in (
                       'wgpu_scene','material_pipeline','texture_resource_manager',
                       'wgpu_effect','scene_renderer','effect_wave','hse_geometry')),
                   str(RT/'src/gs/gpu/authored_painter.cpp'),
                   str(lib), f'-Wl,-rpath,{lib.parent}', '-pthread']
    subprocess.run([*cxx, '-std=c++20', '-mavx2', '-O1', '-g', '-DPS2_GPU',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                    *['-I'+str(p) for p in (tmp_path, RT/'include', RT/'src', ROOT/'native')],
                    str(ROOT/'tests/rendering/geometry/scene_geometry.cpp'), str(RT/'src/gs/gs.cpp'),
                    str(RT/'src/gs/gif.cpp'), str(RT/'src/at1_scene_geometry.cpp'),
                    str(RT/'src/gs/scene_geometry_diag.cpp'),
                    str(RT/'src/at1_native_effect_assets.cpp'), *flags, *sources, '-o', str(binary)], check=True, timeout=120)
    subprocess.run([binary, elf, tim], check=True, timeout=45, env=child_env)
