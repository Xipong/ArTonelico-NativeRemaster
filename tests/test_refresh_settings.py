from pathlib import Path
import subprocess
ROOT=Path(__file__).resolve().parents[1]
def test_refresh_settings_transaction(tmp_path):
    binary=tmp_path/'refresh-settings'
    subprocess.run(['c++','-std=c++20','-Wall','-Wextra','-Werror',
                    '-I'+str(ROOT/'upstream/runtime/host'),
                    str(ROOT/'tests/refresh_settings_cpu.cpp'),'-o',str(binary)],check=True)
    subprocess.run([str(binary),str(tmp_path/'settings/player.ini')],check=True)
