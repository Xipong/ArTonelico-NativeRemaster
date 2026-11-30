"""Native presentation transport and history, with independent policy oracles."""
from pathlib import Path
import os,shlex,subprocess,sys
ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
def test_presentation_exchange(tmp_path):
 exe=tmp_path/'exchange'
 cmd=shlex.split(os.environ.get('CXX','g++'))+['-std=c++20','-Wall','-Wextra','-Werror','-pthread','-I'+str(ROOT/'native'),str(ROOT/'tests/rendering/presentation/presentation_exchange.cpp'),'-o',str(exe)]
 if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1':cmd+=['-fsanitize=address,undefined','-fno-omit-frame-pointer']
 subprocess.run(cmd,check=True,timeout=60)
 result=subprocess.run([str(exe)],check=True,capture_output=True,text=True,timeout=30)
 assert 'presentation exchange: completion identity, retirement and timeline isolation PASS' in result.stdout
 assert 'presented history: exact identities, bounded retention and reset PASS' in result.stdout
