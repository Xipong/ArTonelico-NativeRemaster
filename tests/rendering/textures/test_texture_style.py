"""Real Consumer admission: per-image profile binding, no original game files."""
from pathlib import Path
import os
import subprocess
ROOT=Path(__file__).resolve().parents[3]
GPU=ROOT/'upstream/runtime/runtime/src/render/gpu'
def test_content_bound_profile(tmp_path):
    flags=['-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-pthread']
    if os.environ.get('AT1_HD_SANITIZE')=='1':flags+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
    exe=tmp_path/'style'
    subprocess.run(['g++',*flags,'-I'+str(GPU),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'src'),str(ROOT/'tests/rendering/textures/native_texture_style.cpp'),str(GPU/'at1_hd_textures.cpp'),'-o',str(exe)],check=True)
    r=subprocess.run([str(exe),str(tmp_path/'fixtures')],text=True,capture_output=True)
    assert r.returncode==0,r.stdout+r.stderr
    print(r.stdout)
