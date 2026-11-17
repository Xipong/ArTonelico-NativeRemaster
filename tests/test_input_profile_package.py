"""Actual SOURCE exporter/validator closure, using only invented source fixtures."""
from pathlib import Path
import hashlib
import json
import subprocess
import sys
import zipfile
import pytest
import test_package_port as ep
ROOT=Path(__file__).resolve().parents[1]
CLOSURE=('tools/input_source_profiles.py','tools/build_windows.py','tools/instrument_pointer_units.py',
         'tools/instrument_recipe_pointer_units.py','tools/instrument_battle_pointer_units.py',
         'tools/instrument_menu_keyboard_units.py','tools/instrument_fastboot_units.py')


def test_source_manifest_helper_is_shipped_hashed_and_required(tmp_path,monkeypatch):
    monkeypatch.setenv('AGENT_RUN_DIR',str(tmp_path))
    monkeypatch.setenv('AGENT_OUT_DIR',str(tmp_path))
    case=ep.ExportTests();case.setUp()
    try:
        for name in CLOSURE:
            ep.put(case.project,name,(ROOT/name).read_bytes())
        case.call(source=True)
        with zipfile.ZipFile(case.destination) as archive:
            data=archive.read('tools/input_source_profiles.py')
            manifest=json.loads(archive.read('package-manifest.json'))
            assert manifest['files']['tools/input_source_profiles.py']['sha256']==hashlib.sha256(data).hexdigest()
            # Real build module can import only its helper outside the repository.
            export=tmp_path/'isolated';export.mkdir()
            for name in CLOSURE:
                (export/Path(name).name).write_bytes(archive.read(name))
        subprocess.run([sys.executable,'-I',str(export/'build_windows.py'),'--help'],check=True,capture_output=True,timeout=15)
        code='import sys;sys.path.insert(0,'+repr(str(export))+');import instrument_pointer_units, instrument_recipe_pointer_units, instrument_battle_pointer_units, instrument_menu_keyboard_units'
        subprocess.run([sys.executable,'-I','-c',code],check=True,capture_output=True,timeout=15)
        missing=case.rewrite_archive({'tools/input_source_profiles.py':None})
        with pytest.raises(ValueError,match='required archive inventory missing'):
            ep.port.verify_archive(missing)
        corrupt=tmp_path/'corrupt.zip'
        with zipfile.ZipFile(case.destination) as original,zipfile.ZipFile(corrupt,'w') as target:
            for entry in original.infolist():
                data=original.read(entry.filename)
                if entry.filename=='tools/input_source_profiles.py':data+=b'\n# changed after inventory\n'
                target.writestr(entry,data)
        with pytest.raises(ValueError,match='binding|hash|size|inventory'):
            ep.port.verify_archive(corrupt)
        consumers=CLOSURE[1:-2]
        for retained in consumers:
            changes={name:None for name in consumers if name!=retained}
            changes['tools/input_source_profiles.py']=None
            missing=case.rewrite_archive(changes)
            with pytest.raises(ValueError,match='required archive inventory missing'):
                ep.port.verify_archive(missing)
        assert 'tools/input_source_profiles.py' not in ep.port.SLICE_TOOLS
    finally:
        case.doCleanups()


def test_legacy_source_and_player_do_not_gain_a_dependency(tmp_path,monkeypatch):
    monkeypatch.setenv('AGENT_RUN_DIR',str(tmp_path));monkeypatch.setenv('AGENT_OUT_DIR',str(tmp_path))
    for source in (True,False):
        case=ep.ExportTests();case.setUp()
        try:
            # Valid historical self-contained code, not just an opaque filename.
            ep.put(case.project,'tools/build_windows.py','POINTER_NATIVE_SOURCES = {}\n')
            ep.put(case.project,'tools/instrument_pointer_units.py','EVD_SOURCES = ()\n')
            assert not (case.project/'tools/input_source_profiles.py').exists()
            case.call(source=source)
            assert ep.port.verify_archive(case.destination)['kind']==('source' if source else 'player')
        finally:case.doCleanups()


def test_dependency_detection_uses_code_not_historical_names_or_comments():
    for old in (b'# mentions input_source_profiles.py\npass\n',
                b'"from input_source_profiles import example"\n', b'original owned source\n'):
        assert not ep.port.input_profile_dependency(old)
    for current in (b'from input_source_profiles import DESKTOP_SOURCES\n',
                    b'import input_source_profiles\n',
                    b'path.with_name("input_source_profiles.py")\n'):
        assert ep.port.input_profile_dependency(current)


def test_player_slice_tool_inventory_is_exactly_unchanged():
    legacy=json.loads((ROOT/'tests/input_source_profiles_legacy.json').read_text())
    assert list(ep.port.SLICE_TOOLS)==legacy['package_slice_tools']
