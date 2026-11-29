from pathlib import Path
import os
import subprocess
ROOT=Path(__file__).resolve().parents[3]
def test_sprite_translation(tmp_path):
    binary=tmp_path/'sprite-translation'
    runtime=ROOT/'upstream/runtime/runtime'
    subprocess.run(['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(runtime/'include'),'-I'+str(runtime.parent/'engine/include'),'-I'+str(runtime/'src/gs/gpu'),str(ROOT/'tests/rendering/geometry/sprite_translation_cpu.cpp'),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
