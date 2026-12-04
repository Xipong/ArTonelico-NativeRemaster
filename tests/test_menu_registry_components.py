"""Behavior-preserving retail selector/popup extraction; no game inputs required."""
from pathlib import Path
import os, shutil, subprocess, tempfile, unittest
ROOT=Path(__file__).resolve().parents[1]
class MenuRegistryComponents(unittest.TestCase):
    def test_owner_lookup_and_draw_completion(self):
        cxx=os.environ.get('CXX') or shutil.which('c++')
        if not cxx:self.skipTest('existing C++20 compiler unavailable')
        with tempfile.TemporaryDirectory() as tmp:
            binary=Path(tmp)/'source-ui'
            p=subprocess.run([cxx,'-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),str(ROOT/'tests/menu_registry_components.cpp'),'-o',str(binary)],capture_output=True,text=True,timeout=60)
            self.assertEqual(p.returncode,0,p.stdout+p.stderr)
            env=os.environ.copy();env['ASAN_OPTIONS']=env.get('ASAN_OPTIONS','')+':detect_leaks=0'
            p=subprocess.run([str(binary)],capture_output=True,text=True,timeout=30,env=env)
            self.assertEqual(p.returncode,0,p.stdout+p.stderr);self.assertIn('menu registry actions PASS',p.stdout)
if __name__=='__main__':unittest.main()
