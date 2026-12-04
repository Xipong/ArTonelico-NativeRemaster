import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[3]

def test_native_geometry_contract(tmp_path):
    exe = tmp_path / 'geometry-contract'
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-O2',
                    '-Wall', '-Wextra', '-Werror', '-fsanitize=undefined',
                    '-fno-sanitize-recover=all', '-mavx2',
                    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                    '-I' + str(ROOT / 'native'),
                    '-I' + str(ROOT / 'upstream/runtime/engine/include'),
                    '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    '-I' + str(ROOT / 'upstream/runtime/runtime/src/render/gpu'),
                    str(Path(__file__).with_name('native_geometry_contract_cpu.cpp')),
                    '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)


def test_model_parameter_publication(tmp_path):
    exe = tmp_path / 'model-parameters'
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-O2', '-mavx2',
                    '-Wall', '-Wextra', '-Werror', '-fsanitize=undefined',
                    '-fno-sanitize-recover=all', '-I' + str(ROOT / 'native'),
                    '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    '-I' + str(ROOT / 'upstream/runtime/engine/include'),
                    str(Path(__file__).with_name('native_model_parameters_cpu.cpp')),
                    '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
