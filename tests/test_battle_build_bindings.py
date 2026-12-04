"""A build that selects battle pointer hooks requires the matching sources."""
import importlib.util
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]


def load(name):
    spec = importlib.util.spec_from_file_location('_battle_binding_' + name, ROOT / 'tools' / (name + '.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


builder = load('build_windows')


def test_optional_battle_build_requires_complete_selected_sources(tmp_path):
    assert builder.validate_native_sources(tmp_path) == {}
    sources = builder.BATTLE_NATIVE_SOURCES
    direct = [builder._NATIVE_SOURCES.direct_cmake_source(public) for public in sources]
    cmake = tmp_path / 'CMakeLists.txt'
    cmake.write_text('\n'.join(direct) + '\n')
    expected = {name: builder.digest(ROOT / name) for name in sources}
    assert builder.validate_native_sources(tmp_path, battle_pointer_hooks=True) == expected
    cmake.write_text('\n'.join(direct[:-1]) + '\n')
    with pytest.raises(ValueError, match='absent from runtime CMake consumer'):
        builder.validate_native_sources(tmp_path, battle_pointer_hooks=True)
