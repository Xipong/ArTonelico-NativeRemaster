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


builder, exporter, verifier = (load(n) for n in ('build_windows', 'package_port', 'verify_ru_source_build'))


def test_optional_battle_build_pair_and_partial_or_changed_source(tmp_path):
    assert builder.validate_native_sources(tmp_path) == {}
    for public, staged in builder.BATTLE_NATIVE_SOURCES.items():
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


def test_battle_export_requires_canonical_pair_and_bound_mirrors(tmp_path):
    project, runtime = tmp_path / 'project', tmp_path / 'runtime'
    files = {}
    for name in (*exporter.TEXT_NATIVE_FILES, *exporter.BATTLE_NATIVE_FILES):
        public, staged = project / 'native' / name, runtime / exporter.runtime_native_path(name)
        public.parent.mkdir(parents=True, exist_ok=True)
        staged.parent.mkdir(parents=True, exist_ok=True)
        public.write_bytes(('// fixture ' + name + '\n').encode())
        staged.write_bytes(public.read_bytes())
        files[exporter.runtime_native_path(name)] = exporter.digest(staged)
    args = SimpleNamespace(project=project, runtime_source=runtime, textures=None, renderer='native')
    result = exporter.validate_native_sources(args, {'modified_files': files}, False)
    assert set(result) == {'native/' + n for n in (*exporter.TEXT_NATIVE_FILES, *exporter.BATTLE_NATIVE_FILES)}
    staged = exporter.runtime_native_path(exporter.BATTLE_NATIVE_FILES[0])
    del files[staged]
    with pytest.raises(ValueError, match='missing from runtime binding'):
        exporter.validate_native_sources(args, {'modified_files': files}, False)


def test_source_replay_inserts_battle_only_for_complete_consumer(tmp_path):
    assert verifier.stages_for(tmp_path) == verifier.STAGES
    for public, staged in builder.BATTLE_NATIVE_SOURCES.items():
        path = tmp_path / staged
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('// replay fixture\n')
    stages = verifier.stages_for(tmp_path)
    assert stages[stages.index('ui_text') - 1] == 'battle_pointer'
    assert tuple(n for n in stages if n != 'battle_pointer') == verifier.STAGES
    path.unlink()
    with pytest.raises(ValueError, match='partial or symlink battle'):
        verifier.stages_for(tmp_path)
