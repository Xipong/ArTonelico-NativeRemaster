"""Standalone native input test runner dependency closure."""
from pathlib import Path
import test_native_pc_mouse as runner


def test_standalone_runner_import_without_test_search_path(tmp_path):
    import subprocess,sys
    script=Path(runner.__file__).resolve()
    code='import importlib.util,sys;before=list(sys.path);s=importlib.util.spec_from_file_location("isolated_runner",'+repr(str(script))+');m=importlib.util.module_from_spec(s);s.loader.exec_module(m);assert len(m.PC_MOUSE_LINK_MODULES)==12;assert sys.path==before;assert "_native_pc_mouse_link_profile" not in sys.modules'
    subprocess.run([sys.executable,'-I','-c',code],cwd=tmp_path,check=True,timeout=15)


def test_standalone_runner_missing_profile_fails_clearly(tmp_path):
    import subprocess,sys
    script=tmp_path/'test_native_pc_mouse.py';script.write_bytes(Path(runner.__file__).read_bytes())
    result=subprocess.run([sys.executable,'-I',str(script)],cwd=tmp_path,capture_output=True,text=True,timeout=15)
    assert result.returncode!=0 and 'native input link profile missing/symlink' in result.stderr
