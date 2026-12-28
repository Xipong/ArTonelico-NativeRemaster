"""Transform the generated game units, verify output ownership, and run the resulting projection code."""
from __future__ import annotations
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import pytest
from copy import deepcopy
from native_compilation_fixture import compilation
from native_fixture_build import core_includes

ROOT = Path(__file__).resolve().parents[1]
from aot_stage import sha



def retail_cxx():
    override = shlex.split(os.environ.get('CXX', ''))
    if override:
        return override
    compiler = shutil.which('clang++') or shutil.which('g++')
    assert compiler, 'requires existing C++20 compiler'
    return [compiler]


def test_transform_publishes_bound_files_and_preserves_existing_output(tmp_path, raw_aot):
    from aot_stage import COMPILATION_RECEIPT, validate_compilation_record
    product = compilation('widescreen', raw=raw_aot)
    binding = deepcopy(product.record)
    output = tmp_path / 'wide'
    receipt = product.write(output)
    assert json.loads((output / COMPILATION_RECEIPT).read_bytes()) == receipt
    assert receipt['output'] == {name: sha((output / name).read_bytes()) for name in product.files}
    assert any(receipt['output'][name] != digest for name, digest in receipt['input'].items())
    assert product.record == binding
    assert all((raw_aot / name).read_bytes() == data for name, data in product.original.items())

    previous = (output / COMPILATION_RECEIPT).read_bytes()
    with pytest.raises(ValueError, match='existing output'):
        product.write(output)
    assert (output / COMPILATION_RECEIPT).read_bytes() == previous

    binding['input']['unit_0009.cpp'] = '0' * 64
    with pytest.raises(ValueError, match='raw producer/inventory'):
        validate_compilation_record(binding, complete=False)


@pytest.mark.parametrize('value', ['{"a":1,"a":2}', '{"a":NaN}', '{} {}'])
def test_binding_json_rejects_ambiguous_values(tmp_path, value):
    from aot_stage import RAW_RECEIPT
    source = tmp_path / 'units'
    source.mkdir()
    (source / 'units.hpp').write_text('// parser fixture\n')
    (source / 'unit_0000.cpp').write_text('// parser fixture\n')
    path = source / RAW_RECEIPT
    path.write_text(value)
    output = tmp_path / 'generated'
    result = subprocess.run([sys.executable, ROOT / 'tools/native_compilation.py', '--input', source,
                             '--elf', ROOT / 'game-data/boot.elf', '--output', output,
                             '--translator', sys.executable, '--entries', source / 'units.hpp'],
                            text=True, capture_output=True, timeout=30)
    assert result.returncode != 0
    assert any(message in result.stderr for message in ('duplicate binding key', 'invalid JSON constant', 'Extra data'))
    assert not output.exists()


def test_transformed_projection_preserves_guest_registers_and_coordinates(tmp_path, raw_aot):
    """Execute production-generated hooks, not a separately hand-inserted callback."""
    elf = Path(os.environ['AT1_ELF'])
    include = ROOT / 'upstream/runtime/runtime/include'
    product = compilation('widescreen', raw=raw_aot, elf=elf)
    text3 = product.files['unit_0090.cpp'].decode()
    def part(lo, hi):
        return text3[text3.index(f'L_{lo:08X}:'):text3.index(f'L_{hi:08X}:')]
    body = ''.join(part(lo, hi) for lo, hi in [(0x341c70, 0x341cb8), (0x341f68, 0x341f90), (0x342450, 0x342788)])
    labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
    cases = [(i, label) for i, label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', text3) if label in labels]
    entry = dict((label, i) for i, label in cases)['L_00342450']
    switch = ''.join(f'case {i}u:goto {label};\n' for i, label in cases)
    body = body.replace('unit_0090(', 'native_unit(')
    text2 = product.files['unit_0028.cpp'].decode()
    projection = text2[text2.index('L_001A24E0:\n') + len('L_001A24E0:\n'):]
    projection = projection.split('    set32(c.r[20], c.r[20].w[0] + 80u);', 1)[0]
    slices = tmp_path / 'actual-slices.cpp'
    slices.write_text('#include "at1_widescreen.hpp"\n#include "ps2/generated.hpp"\n#include <stdexcept>\nusing namespace ps2;\n'
        'void native_unit(Cpu &c, std::uint32_t entry, std::uint32_t depth){switch(entry){' + switch +
        'default:throw std::runtime_error("unselected edge");}\n' + body + '}\n' +
        f'void native_projection_3d(Cpu &c){{native_unit(c,{entry},0);}}\n' +
        'void native_projection_2d(Cpu &c){\n' + projection + '}\n')
    # Reuse the established real memory/CPU harness, replacing only its test main.
    harness = (ROOT / 'tests/native_widescreen_test.cpp').read_text().split('int main(', 1)[0]
    harness += r'''int main(int argc,char **argv){try{
    check(argc==2,"ELF required");std::ifstream input(argv[1],std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});load(elf);
    auto &patch=at1_widescreen::session();check(!patch.enabled(),"default must be disabled");
    auto c=camera_cpu();native_projection_3d(c);auto base_cpu=c;
    std::array<std::uint32_t,16> base{};std::memcpy(base.data(),g_ram+0x1700000,64);
    auto two=[&](float zoom){Cpu d{};d.budget=4567;d.pc=0x1a24e0;
        d.r[17].w[0]=0x1600000;d.r[20].w[0]=0x1610000;st32(0x16000e8,bits(zoom));
        native_projection_2d(d);check(ld32(0x1610090)==bits(zoom*1024),"X seam");
        check(ld32(0x16100a4)==bits(zoom*1024)&&ld32(0x16100b8)==bits(zoom*-1024),"continued Y/Z");
        check(d.budget==4567&&d.pc==0x1a24e0,"no early return/control mutation");};
    for(float z:{0.5f,1.0f,2.0f})two(z);
    check(patch.observation_3d_hits()==0&&patch.observation_2d_hits()==0,"disabled counters");
    std::string error;check(patch.bind_cold_boot(elf,error),error.c_str());
    c=camera_cpu();native_projection_3d(c);check(c.pc==base_cpu.pc&&c.budget==base_cpu.budget,"3D ABI/budget");
    std::array<std::uint32_t,16> result{};std::memcpy(result.data(),g_ram+0x1700000,64);
    check(base[0]==bits(2),"original M00");
    check(base==result,"original projection changed");
    check(std::memcmp(&c,&base_cpu,sizeof c)==0,"projection Cpu changed");
    for(float z:{0.5f,1.0f,2.0f})two(z);
    check(patch.observation_3d_hits()==1&&patch.observation_2d_hits()==3,"exact inline hook counts");
    std::cout<<"PASS production inline session hooks: disabled/original, 3D matrix, 3 zooms Y/Z continuation; no game/window\n";
    return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
'''
    main = tmp_path / 'harness.cpp'
    main.write_text(harness)
    cxx = retail_cxx()
    binary = tmp_path / 'actual-hooks'
    command = [*cxx, '-std=c++20', '-iquote', ROOT / 'tests', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-unused-parameter',
               '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
               '-I' + str(ROOT / 'native'), '-I' + str(include),
               '-I' + str(ROOT / 'upstream/runtime/engine/include'), *('-I' + str(path) for path in core_includes()),
               str(ROOT / 'native/at1_widescreen.cpp'),
               str(slices), str(main), '-o', str(binary)]
    compile_result = subprocess.run(command, capture_output=True, text=True, timeout=120)
    assert compile_result.returncode == 0, compile_result.stderr
    actual = subprocess.run([str(binary), str(elf)], capture_output=True, text=True, timeout=30)
    assert actual.returncode == 0, actual.stderr
    assert 'PASS production inline session hooks' in actual.stdout
