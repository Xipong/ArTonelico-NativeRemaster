"""The production PLAYER always ships the same bound HD sampler and consumer."""
import copy
from pathlib import Path
import shutil
from types import SimpleNamespace

import pytest

import importlib.util

ROOT = Path(__file__).resolve().parents[3]

def load_tool(name):
    spec = importlib.util.spec_from_file_location(name, ROOT / 'tools' / (name + '.py'))
    assert spec is not None and spec.loader is not None, name
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module

builder, exporter, tree = map(load_tool, ('build_windows', 'package_port', 'source_tree_binding'))

RUNTIME = ROOT / 'upstream/runtime'
HD = 'upstream/runtime/runtime/src/render/gpu/at1_hd_textures.cpp'
HD_RUNTIME_SOURCE = builder.HD_NATIVE_SOURCES[HD]
SHADER = 'runtime/src/render/gpu/hwdraw.wgsl'

@pytest.fixture(scope='module')
def source_identity():
    # A real identity is needed even when all the inputs are committed.
    return tree.validate(RUNTIME, tree.capture(RUNTIME))

@pytest.fixture
def staged(tmp_path, source_identity):
    names = {*(path for public, path in exporter.package_native_sources().items() if public != path), *exporter.ADX_SOURCES,
             *builder.FMV_PRODUCER_HEADERS, *builder._NATIVE_SOURCES.SCENE_CAMERA_HEADERS,
             *exporter.COMPONENT_CONSUMERS,
             SHADER, 'CMakeLists.txt'}
    for name in names:
        path = tmp_path / name
        path.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(RUNTIME / name, path)
    return tmp_path, copy.deepcopy(source_identity), SimpleNamespace(project=ROOT, runtime_source=tmp_path)

def build(runtime):
    return builder.validate_native_sources(runtime, ui_text_hooks=True, name_text_hooks=True,
                                           battle_pointer_hooks=True, texture_label_hooks=True)

def test_builder_exporter_share_hd_inventory_and_exact_bytes(staged):
    runtime, identity, args = staged
    assert builder.HD_NATIVE_SOURCES == exporter.HD_NATIVE_SOURCES
    assert builder.HD_SAMPLING_SOURCE == exporter.HD_SAMPLING_SOURCE
    expected = {public: builder.digest(ROOT / public) for public in (*builder.HD_NATIVE_SOURCES, builder.HD_SAMPLING_SOURCE)}
    for inventory in (build(runtime), exporter.validate_native_sources(args, identity)):
        assert {key: inventory[key] for key in expected} == expected

@pytest.mark.parametrize('drift', ['missing', 'bytes', 'symlink', 'binding', 'shader', 'cmake'])
def test_partial_or_stale_hd_refused_at_build_and_export(staged, drift):
    runtime, identity, args = staged
    path = runtime / HD_RUNTIME_SOURCE
    if drift == 'missing':
        path.unlink()
    elif drift == 'bytes':
        path.write_bytes(path.read_bytes() + b'// changed\n')
    elif drift == 'symlink':
        path.unlink(); path.symlink_to(ROOT / HD)
    elif drift == 'binding':
        del identity['source_files'][HD_RUNTIME_SOURCE]
    elif drift == 'shader':
        (runtime / SHADER).write_text('// missing HD sampler\n')
    else:
        cmake = runtime / 'CMakeLists.txt'
        cmake.write_text(cmake.read_text().replace(HD_RUNTIME_SOURCE, ''))
    if drift != 'binding':
        with pytest.raises(ValueError):
            build(runtime)
    with pytest.raises((ValueError, FileNotFoundError)):
        exporter.validate_native_sources(args, identity)

@pytest.mark.parametrize('textures', [None, 'read-only/replacements'])
def test_player_requires_hd_consumer_even_without_external_texture_pack(staged, textures):
    runtime, identity, args = staged
    args.textures = textures
    for source in builder.HD_NATIVE_SOURCES.values():
        (runtime / source).unlink()
    with pytest.raises((ValueError, FileNotFoundError)):
        exporter.validate_native_sources(args, identity)
