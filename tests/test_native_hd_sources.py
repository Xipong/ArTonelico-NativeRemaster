"""Complete HD source groups, shader embedding and legacy opt-in admission."""
import hashlib
import importlib.util
from pathlib import Path
import shutil
from types import SimpleNamespace

import pytest

ROOT = Path(__file__).resolve().parents[1]

def load(name):
    spec = importlib.util.spec_from_file_location(name, ROOT / 'tools' / (name + '.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module

builder, exporter = load('build_windows'), load('package_port')

@pytest.fixture
def staged(tmp_path):
    maps = {**builder.TEXT_NATIVE_SOURCES, **builder.RU_NATIVE_SOURCES,
            **builder.NAME_NATIVE_SOURCES, **builder.HD_NATIVE_SOURCES}
    for public, mirror in maps.items():
        path = tmp_path / mirror
        path.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / public, path)
    shader = tmp_path / 'runtime/src/gs/gpu/gs.wgsl'
    shader.write_bytes(b'// source-binding fixture\n' + (ROOT / builder.HD_SAMPLING_SOURCE).read_bytes())
    (tmp_path / 'CMakeLists.txt').write_text('add_library(runtime runtime/src/gs/gpu/at1_hd_textures.cpp)\n')
    binding = {'modified_files': {mirror: builder.digest(tmp_path / mirror) for mirror in maps.values()}}
    args = SimpleNamespace(project=ROOT, runtime_source=tmp_path, textures=None, renderer=None)
    return tmp_path, binding, args

def test_builder_exporter_share_hd_inventory_and_exact_mirrors(staged):
    runtime, binding, args = staged
    assert builder.HD_NATIVE_SOURCES == exporter.HD_NATIVE_SOURCES
    assert builder.HD_SAMPLING_SOURCE == exporter.HD_SAMPLING_SOURCE
    result = builder.validate_native_sources(runtime)
    assert len(result) == len(builder.TEXT_NATIVE_SOURCES) + len(builder.RU_NATIVE_SOURCES) + len(builder.NAME_NATIVE_SOURCES) + len(builder.HD_NATIVE_SOURCES) + 1
    assert exporter.validate_native_sources(args, binding, False) == result

@pytest.mark.parametrize('drift', ['missing', 'bytes', 'symlink', 'binding', 'shader', 'cmake'])
def test_partial_or_stale_hd_refused_at_build_and_export(staged, drift):
    runtime, binding, args = staged
    public = 'native/at1_hd_textures.cpp'
    name = builder.HD_NATIVE_SOURCES[public]
    path = runtime / name
    if drift == 'missing':
        path.unlink()
    elif drift == 'bytes':
        path.write_bytes(path.read_bytes() + b'// changed\n')
    elif drift == 'symlink':
        path.unlink(); path.symlink_to(ROOT / public)
    elif drift == 'binding':
        del binding['modified_files'][name]
    elif drift == 'shader':
        (runtime / 'runtime/src/gs/gpu/gs.wgsl').write_text('// missing HD sampler\n')
    else:
        (runtime / 'CMakeLists.txt').write_text('# absent HD source\n')
    if drift != 'binding':
        with pytest.raises(ValueError):
            builder.validate_native_sources(runtime)
    with pytest.raises(ValueError):
        exporter.validate_native_sources(args, binding, False)

def test_native_texture_personalization_requires_actual_hd_consumer(staged):
    runtime, binding, args = staged
    for public, mirror in builder.HD_NATIVE_SOURCES.items():
        (runtime / mirror).unlink()
        del binding['modified_files'][mirror]
    args.renderer, args.textures = 'native', 'X:/external/read-only/replacements'
    with pytest.raises(ValueError, match='native HD runtime'):
        exporter.validate_native_sources(args, binding, False)
    args.textures = None
    assert builder.HD_SAMPLING_SOURCE not in exporter.validate_native_sources(args, binding, False)
