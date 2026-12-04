"""Compile and dispatch the current production texture shader on the Vulkan fixture SDK."""
import os
from pathlib import Path
import shlex
import struct
import subprocess

from vulkan_fixture import HEADERS, ROOT, library_path


SHADER = ROOT / 'upstream/runtime/runtime/src/render/gpu/hwdraw.wgsl'
BACKENDS = ('vulkan', 'vulkan-cpu')


def words(*value):
    return struct.pack(f'<{len(value)}I', *value)


def probe_input(setup, arena, fmt, width, height, payload, pixels, workgroups):
    return (words(len(setup) // 4, len(arena) // 4, fmt, width, height,
                  len(payload) // 4, pixels, workgroups) + setup + arena + payload)


def dispatch(work_dir: Path, backend, entry, probe, inputs):
    work_dir = work_dir.resolve()
    work_dir.mkdir(parents=True, exist_ok=True)
    source = work_dir / 'texture-probe.wgsl'
    input_path = work_dir / 'texture-probe-input.bin'
    pixels = work_dir / 'texture-probe-pixels.bin'
    source.write_text(SHADER.read_text() + '\n' + probe)
    input_path.write_bytes(b''.join(inputs))
    library = library_path()
    binary = work_dir / ('texture-probe.exe' if os.name == 'nt' else 'texture-probe')
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    if os.name == 'nt':
        import_library = library.with_name('libat1_vulkan.dll.a')
        link = [str(import_library if import_library.is_file() else library)]
    else:
        link = [str(library), '-Wl,-rpath,' + str(library.parent)]
    gpu_source = SHADER.parent
    subprocess.run([*compiler, '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-pthread',
                    '-I' + str(HEADERS), '-I' + str(gpu_source), '-I' + str(ROOT / 'native'),
                    '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    str(ROOT / 'tests/rendering/vulkan/texture_storage_probes.cpp'),
                    str(gpu_source / 'at1_hd_textures.cpp'), *link, '-o', str(binary)], check=True, timeout=120)
    env = os.environ.copy()
    if os.name == 'nt':
        env['PATH'] = str(library.parent) + os.pathsep + env.get('PATH', '')
    result = subprocess.run([str(binary), backend, str(source), entry, str(input_path), str(pixels)],
                            stdout=subprocess.PIPE, text=True, check=True, env=env, timeout=120)
    return {'backend': backend.removesuffix('-cpu'), 'name': result.stdout.strip()}, pixels.read_bytes()
