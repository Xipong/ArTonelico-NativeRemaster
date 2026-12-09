"""Exercise build and input tools from the relocated SOURCE archive."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tests'))
import test_package_port as packages


def test_exported_input_tools_start_outside_the_checkout(tmp_path, monkeypatch):
    monkeypatch.setenv('AGENT_RUN_DIR', str(tmp_path))
    monkeypatch.setenv('AGENT_OUT_DIR', str(tmp_path))
    case = packages.ExportTests()
    case.setUp()
    try:
        shutil.copytree(ROOT / 'tools', case.project / 'tools', dirs_exist_ok=True,
                        ignore=shutil.ignore_patterns('__pycache__'))
        manifest = 'native/at1_menu_keyboard_sites.inc'
        shutil.copy2(ROOT / manifest, case.project / manifest)
        case.call(source=True)
        with zipfile.ZipFile(case.destination) as archive:
            archive.extractall(tmp_path / 'relocated')
    finally:
        case.doCleanups()

    # An omitted dependency now fails at the same entry point used by a
    # contributor. A rename or consolidation behind that entry point is free.
    tool_dir = tmp_path / 'relocated' / 'tools'
    env = dict(os.environ, PYTHONNOUSERSITE='1')
    env.pop('PYTHONPATH', None)
    for command in ('build_windows', 'instrument_pointer_units',
                    'instrument_recipe_pointer_units', 'instrument_battle_pointer_units',
                    'instrument_menu_keyboard_units'):
        result = subprocess.run([sys.executable, '-B', tool_dir / (command + '.py'), '--help'],
                                cwd=tmp_path, capture_output=True, text=True, env=env, timeout=30)
        assert result.returncode == 0, result.stderr
        assert 'usage:' in result.stdout
