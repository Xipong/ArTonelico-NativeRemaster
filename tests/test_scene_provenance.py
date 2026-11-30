from pathlib import Path
import subprocess
import os
ROOT=Path(__file__).resolve().parents[1]


def test_scene_provenance_cpu(tmp_path):
    binary=tmp_path/'provenance'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-O1','-g','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/scene_provenance_cpu.cpp'),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True,env=dict(os.environ,ASAN_OPTIONS="detect_leaks=0:halt_on_error=1"))


def test_exported_provenance_header_compiles():
    from native_header_delivery import check_resource_header
    check_resource_header('at1_scene_provenance.hpp')
