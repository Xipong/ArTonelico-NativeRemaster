"""Actual SOURCE exporter/validator closure, using only invented source fixtures."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import subprocess
import zipfile
import pytest
import test_package_port as ep
ROOT=Path(__file__).resolve().parents[2]
CONSUMERS=('tools/build_windows.py','tools/instrument_pointer_units.py',
           'tools/instrument_recipe_pointer_units.py','tools/instrument_battle_pointer_units.py')
CLOSURE=('tools/input_source_profiles.py',*CONSUMERS,'tools/instrument_menu_keyboard_units.py',
         'tools/instrument_fastboot_units.py','tools/native_sources.py','tools/build_optimization.py')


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
            # Use only the exported tools; isolated Python cannot borrow from the checkout.
            export=tmp_path/'isolated';export.mkdir()
            for name in CLOSURE:
                (export/Path(name).name).write_bytes(archive.read(name))
        help_result=subprocess.run([sys.executable,'-I',str(export/'build_windows.py'),'--help'],capture_output=True,text=True,timeout=15)
        assert help_result.returncode==0,help_result.stdout+help_result.stderr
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
        for retained in CONSUMERS:
            changes={name:None for name in CONSUMERS if name!=retained}
            changes['tools/input_source_profiles.py']=None
            missing=case.rewrite_archive(changes)
            with pytest.raises(ValueError,match='required archive inventory missing'):
                ep.port.verify_archive(missing)
    finally:
        case.doCleanups()


def test_standalone_consumers_cannot_omit_native_input_dependency(tmp_path,monkeypatch):
    monkeypatch.setenv('AGENT_RUN_DIR',str(tmp_path));monkeypatch.setenv('AGENT_OUT_DIR',str(tmp_path))
    for source in (True,False):
        case=ep.ExportTests();case.setUp()
        try:
            ep.put(case.project,'tools/build_windows.py','POINTER_NATIVE_SOURCES = {}\n')
            ep.put(case.project,'tools/instrument_pointer_units.py','EVD_SOURCES = ()\n')
            (case.project/'tools/input_source_profiles.py').unlink()
            assert not (case.project/'tools/input_source_profiles.py').exists()
            result=case.call(source=source,success=False)
            assert 'missing/symlink' in result['error'] or 'missing regular input' in result['error']
            assert not case.destination.exists()
        finally:case.doCleanups()
