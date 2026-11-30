import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[3]

def test_native_geometry_contract(tmp_path):
    native = ROOT / 'native' / 'at1_geometry.hpp'
    mirror = ROOT / 'upstream/runtime/runtime/include/at1_geometry.hpp'
    assert not mirror.exists()
    cmake = ROOT / 'upstream/runtime/CMakeLists.txt'
    assert '${AT1_NATIVE_SOURCE_DIR}/at1_geometry.hpp' in cmake.read_text()
    # Exercise the real format-sensitive caller, with only its RAM owner
    # replaced. This catches a caller rejecting a view the lower cache reuses.
    hip = (ROOT / 'upstream/runtime/runtime/include/at1_hip_scene.hpp').read_text()
    helpers = hip[hip.index('inline unsigned physical'):hip.index('inline unsigned next_record')]
    index = hip[hip.index('struct TextureIndex'):hip.index('using UvWord=')]
    history = (hip[hip.index('using UvWord='):hip.index('struct Mesh {')] +
               hip[hip.index('struct UvOutput {'):hip.index('// The Micro plugin')])
    (tmp_path / 'hip_index_fixture.hpp').write_text(
        '#include <stdexcept>\n#include "ps2/state.hpp"\nnamespace ps2::hip_scene {\n'
        'inline constexpr unsigned kRamSize=32u<<20;\n'
        'inline std::vector<std::uint8_t> test_ram(kRamSize);\n'
        'inline auto *PS2_RAM=test_ram.data();\n' + helpers + index + history + '\n}\n')
    exe = tmp_path / 'geometry-contract'
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-O2',
                    '-Wall', '-Wextra', '-Werror', '-fsanitize=undefined',
                    '-fno-sanitize-recover=all', '-I' + str(native.parent),
                    '-I' + str(tmp_path),
                    '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    '-I' + str(ROOT / 'upstream/runtime/runtime/src/gs/gpu'),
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
