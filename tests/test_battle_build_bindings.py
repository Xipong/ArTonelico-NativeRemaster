"""Optional battle consumer stays bound through build, export and SOURCE replay."""
import importlib.util
from pathlib import Path
from types import SimpleNamespace

import pytest

ROOT = Path(__file__).resolve().parents[1]


def load(name):
    spec = importlib.util.spec_from_file_location('_battle_binding_' + name, ROOT / 'tools' / (name + '.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


builder, exporter = (load(n) for n in ('build_windows', 'package_port'))


def test_optional_battle_build_requires_canonical_pair(tmp_path):
    assert builder.validate_native_sources(tmp_path) == {}
    sources = builder.BATTLE_NATIVE_SOURCES
    assert all(public == staged for public, staged in sources.items())
    direct = [builder._NATIVE_SOURCES.direct_cmake_source(public) for public in sources]
    cmake = tmp_path / 'CMakeLists.txt'
    cmake.write_text('\n'.join(direct) + '\n')
    expected = {name: builder.digest(ROOT / name) for name in sources}
    assert builder.validate_native_sources(tmp_path, battle_pointer_hooks=True) == expected
    cmake.write_text(direct[0] + '\n')
    with pytest.raises(ValueError, match='absent from runtime CMake consumer'):
        builder.validate_native_sources(tmp_path)
    cmake.write_text('\n'.join(direct) + '\n')
    public = next(iter(sources))
    mirror = tmp_path / builder._NATIVE_SOURCES.native_mirrors(Path(public).name)[public]
    mirror.parent.mkdir(parents=True)
    mirror.write_bytes((ROOT / public).read_bytes())
    with pytest.raises(ValueError, match='retired native runtime mirror'):
        builder.validate_native_sources(tmp_path)


def test_battle_export_requires_canonical_pair_and_rejects_bound_mirrors(tmp_path, monkeypatch):
    import test_package_port as fixtures
    monkeypatch.setenv('AGENT_RUN_DIR', str(tmp_path))
    case = fixtures.ExportTests()
    case.setUp()
    try:
        args = SimpleNamespace(project=case.project, runtime_source=case.runtime)
        result = exporter.validate_native_sources(args, case.runtime_identity)
        assert {'native/' + n for n in exporter.BATTLE_NATIVE_FILES} <= result.keys()
        name = exporter.BATTLE_NATIVE_FILES[0]
        public = 'native/' + name
        mirror = case.runtime / exporter._NATIVE_SOURCES.native_mirrors(name)[public]
        mirror.parent.mkdir(parents=True, exist_ok=True)
        mirror.write_bytes((case.project / public).read_bytes())
        case.rebind_runtime_receipt()
        with pytest.raises(ValueError, match='retired native runtime mirror in source binding'):
            exporter.validate_native_sources(args, case.runtime_identity)
    finally:
        case.doCleanups()
