"""Known producer closure in shipped SOURCE and historical PLAYER inventories.

Set AT1_COMPOSED_SOURCE_ROOT to a private validated composition stage directory
to exercise relocated snapshot APIs against actual composed AOT, without
shipping, regenerating or modifying that code. AT1_ELF supplies its retail ELF.
AT1_LABEL_PREDECESSOR can select a separately generated final audio stage.
"""
import io
import os
from pathlib import Path
import subprocess
import sys
import zipfile

import pytest
import test_package_port as ep
from test_native_build_inputs import source_export, args as source_args, rewrite_archive

ROOT = Path(__file__).resolve().parents[1]
build = ep.port.build_helper()
SCENE_TOOLS = ('tools/instrument_scene_units.py', 'tools/instrument_battle_pointer_units.py',
               'tools/instrument_fastboot_units.py', 'tools/input_source_profiles.py')


def test_known_lazy_import_closure_follows_bundled_code():
    read = lambda name: (ROOT/name).read_bytes()
    assert build.composition_source_tools(SCENE_TOOLS[:1], read) == SCENE_TOOLS
    names = ep.port.name_source_tools(read)
    labels = build.texture_label_source_files(ROOT)
    for helper in ('instrument_recipe_pointer_units', 'instrument_pointer_units',
                   'instrument_dialogue_pointer_units', 'instrument_widescreen_units',
                   'instrument_fastboot_units', 'input_source_profiles', 'instrument_ui_text_units',
                   'game_source_bindings'):
        assert 'tools/'+helper+'.py' in names
        assert 'tools/'+helper+'.py' in labels
    assert 'config/game-bindings/slps-25604-ui.json' in names
    assert {'tools/instrument_hse_dma_units.py', 'tools/instrument_hse_owner_units.py'} <= labels.keys()
    for old in (b'# import instrument_recipe_pointer_units\n',
                b'"import instrument_recipe_pointer_units"\n', b'def reviewed_original(s): return s\n'):
        assert ep.port.name_source_tools(lambda name: old) == ep.port.NAME_SOURCE_TOOLS
    profile = build.resource_profile(ROOT)
    assert set(profile.SCENE_OBSERVER_INPUTS) <= profile.adapter_sources(ROOT).keys()


def test_current_source_binds_helpers_and_refuses_missing_or_rehashed_helper(source_export):
    case = source_export
    ep.port.export(source_args(case))
    for name in ('tools/instrument_battle_pointer_units.py', 'tools/instrument_recipe_pointer_units.py',
                 'tools/input_source_profiles.py'):
        with pytest.raises(ValueError, match='missing|inventory'):
            ep.port.verify_archive(rewrite_archive(case, {name: None}))
        with pytest.raises(ValueError, match='binding|mismatch|inventory'):
            ep.port.verify_archive(rewrite_archive(case, {name: b'# changed but rehashed\n'}))
        path = case.project/name
        original = path.read_bytes()
        path.unlink()
        try:
            with pytest.raises(ValueError, match='texture-label source missing/symlink'):
                build.texture_label_source_files(case.project)
        finally:
            path.write_bytes(original)


def test_legacy_name_source_keeps_its_self_contained_roster(tmp_path, monkeypatch):
    monkeypatch.setenv('AGENT_RUN_DIR', str(tmp_path))
    monkeypatch.setenv('AGENT_OUT_DIR', str(tmp_path))
    case = ep.ExportTests(); case.setUp()
    try:
        case.name_sources()
        case.call(source=True)
        with zipfile.ZipFile(case.destination) as archive:
            assert 'tools/instrument_recipe_pointer_units.py' not in archive.namelist()
        assert ep.port.verify_archive(case.destination)['kind'] == 'source'
    finally:
        case.doCleanups()


@pytest.mark.parametrize('current', [False, True])
def test_label_player_preserves_its_recorded_helper_roster(current):
    # Source-only provenance check, with no invented claim of an enabled AOT
    # producer, native executable or label package. PLAYER does not ship Python.
    mappings = {**build.TEXTURE_LABEL_NATIVE_SOURCES, 'native/at1_native_ui.hpp': 'runtime/include/at1_native_ui.hpp'}
    canonical = {name: build.digest(ROOT/name) for name in mappings}
    sources = build.texture_label_source_files(ROOT)
    if not current:
        sources = {name: value for name, value in sources.items() if name in build.TEXTURE_LABEL_TOOLS}
    manifest = {'kind': 'player', 'files': {}, 'provenance': {
        'texture_label_source_files': sources, 'canonical_native_sources': canonical,
        'runtime_source': {'modified_files': {mirror: canonical[name] for name, mirror in mappings.items()}}}}
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, 'w'):
        pass
    with zipfile.ZipFile(buffer) as archive:
        ep.port.verify_texture_labels(archive, manifest, set(), set())


def test_relocated_actual_composed_snapshots(source_export, tmp_path):
    stage_root = os.environ.get('AT1_COMPOSED_SOURCE_ROOT')
    elf = Path(os.environ.get('AT1_ELF', ROOT/'game-data/boot.elf'))
    if not stage_root or not elf.is_file():
        pytest.skip('explicit composed AOT stages and verified retail ELF required')
    label_stage = Path(os.environ.get('AT1_LABEL_PREDECESSOR', Path(stage_root)/'composition-audio'))
    if not label_stage.is_dir():
        pytest.skip('actual composed audio predecessor required')
    case = source_export
    ep.port.export(source_args(case))
    relocated = tmp_path/'relocated source with spaces'
    with zipfile.ZipFile(case.destination) as archive:
        archive.extractall(relocated)
    code = r'''import importlib,pathlib,sys
root,stages,elf,label_stage=map(pathlib.Path,sys.argv[1:])
sys.path.insert(0,str(root/'tools'))
names=importlib.import_module('instrument_name_text_units')
resource=importlib.import_module('instrument_resource_units')
labels=importlib.import_module('instrument_texture_label_units')
raw=(stages/'composition-raw/unit_0005.cpp').read_text()
assert names.reviewed_original((stages/'composition-recipe_pointer/unit_0005.cpp').read_text())==raw
assert names.snapshot(stages/'composition-ui_text',elf)['format']=='at1-name-unit-input-v1'
assert resource.validate(resource.read_inputs(stages/'composition-name_text'),elf)['elf_sha256']
assert labels.snapshot(label_stage,elf)['format']=='at1-texture-label-unit-input-v1'
for name,module in tuple(sys.modules.items()):
    if name.startswith(('instrument_', 'compile_native_', 'game_source_bindings')) or name in ('resource_profile','artonelico_resources'):
        assert pathlib.Path(module.__file__).resolve().parent==root/'tools',module.__file__
print('RELOCATED COMPOSED SNAPSHOTS PASS')
'''
    result = subprocess.run([sys.executable, '-I', '-B', '-c', code, str(relocated.resolve()),
        str(Path(stage_root).resolve()), str(elf.resolve()), str(label_stage.resolve())], cwd=relocated,
        capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout+result.stderr
    assert 'RELOCATED COMPOSED SNAPSHOTS PASS' in result.stdout
