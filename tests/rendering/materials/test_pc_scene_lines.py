"""Production discrete geometry rendered against a logical GS cell oracle."""
from pathlib import Path
import os
import re
import subprocess
from cpp_source import scope

ROOT=Path(__file__).resolve().parents[3]


def test_discrete_lines_points(tmp_path):
    hw=(ROOT/'upstream/runtime/runtime/src/render/gpu/hwdraw.cpp').read_text()
    declarations=re.search(r'^constexpr std::uint32_t kPrimWords =[^\n]+',hw,re.M).group()
    code='''#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <stdexcept>
#include <vector>
#include <iostream>
'''+ '[[maybe_unused]] '+declarations+'\n'+scope(hw,'struct Vtx {')+';\nstruct {std::vector<Vtx> vertices;std::vector<unsigned> setups;} LV;\nfloat f(unsigned u){return std::bit_cast<float>(u);}\n'
    for signature in ('void corner(', 'bool scene_line_channel(', 'bool scene_discrete_shape_ok(',
                      'void scene_discrete_shape_vertices(', 'std::uint32_t scene_edge(',
                      'void scene_discrete_target_edges('):
        code+=scope(hw,signature)+'\n'
    code+=(Path(__file__).with_name('pc_scene_lines_cpu.cpp')).read_text()
    source=tmp_path/'lines.cpp';source.write_text(code);binary=tmp_path/'lines'
    flags=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie'] if os.environ.get('AT1_LINE_SANITIZE')=='1' else []
    subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O2','-Wall','-Wextra','-Werror','-ffp-contract=off',*flags,str(source),'-o',str(binary)],check=True)
    result=subprocess.run([str(binary)],capture_output=True,text=True)
    assert result.returncode==0,result.stdout+result.stderr
    assert 'discrete coverage and attributes PASS' in result.stdout
