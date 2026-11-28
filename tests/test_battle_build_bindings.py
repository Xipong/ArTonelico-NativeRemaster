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


def test_optional_battle_build_pair_and_partial_or_changed_source(tmp_path):
    assert builder.validate_native_sources(tmp_path) == {}
    for public, staged in builder.BATTLE_NATIVE_SOURCES.items():
        if public == staged:
            (tmp_path/'CMakeLists.txt').write_text(builder._NATIVE_SOURCES.direct_cmake_source(public))
            continue
        path = tmp_path / staged
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes((ROOT / public).read_bytes())
    expected = {n: builder.digest(ROOT / n) for n in builder.BATTLE_NATIVE_SOURCES}
    assert builder.validate_native_sources(tmp_path, battle_pointer_hooks=True) == expected
    path.write_bytes(b'// stale battle owner\n')
    with pytest.raises(ValueError, match='source mismatch'):
        builder.validate_native_sources(tmp_path)
    path.unlink()
    with pytest.raises(ValueError, match='missing or symlink'):
        builder.validate_native_sources(tmp_path)


def test_battle_export_requires_canonical_pair_and_bound_mirrors(tmp_path, monkeypatch):
    import test_package_port as fixtures
    monkeypatch.setenv('AGENT_RUN_DIR', str(tmp_path))
    case = fixtures.ExportTests()
    case.setUp()
    try:
        args = SimpleNamespace(project=case.project, runtime_source=case.runtime)
        result = exporter.validate_native_sources(args, case.runtime_identity)
        assert {'native/' + n for n in exporter.BATTLE_NATIVE_FILES} <= result.keys()
        staged = case.runtime / exporter.runtime_native_path(exporter.BATTLE_NATIVE_FILES[0])
        content = staged.read_bytes()
        staged.unlink()
        case.rebind_runtime_receipt()
        staged.write_bytes(content)
        with pytest.raises(ValueError, match='missing from runtime binding'):
            exporter.validate_native_sources(args, case.runtime_identity)
    finally:
        case.doCleanups()
