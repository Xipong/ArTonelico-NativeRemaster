"""Bounded metadata logger, plus compilation of the production caption caller."""
from pathlib import Path
import os
import subprocess
import tempfile
ROOT = Path(__file__).resolve().parents[1]
def test_caption_geometry():
    with tempfile.TemporaryDirectory() as folder:
        exe=Path(folder)/'trace'
        subprocess.run(['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror',
                        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                        '-I'+str(ROOT/'native'),str(ROOT/'tests/caption_geometry_cpu.cpp'),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
        subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsyntax-only',
                        '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
                        str(ROOT/'native/at1_texture_labels.cpp')],check=True)
        assert (ROOT/'native/at1_caption_geometry.hpp').read_bytes()==(ROOT/'upstream/runtime/runtime/include/at1_caption_geometry.hpp').read_bytes()
if __name__=='__main__':test_caption_geometry()
