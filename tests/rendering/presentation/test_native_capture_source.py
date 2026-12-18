"""Actual capture and curve authors compared with authenticated retail AOT."""
from pathlib import Path
import os
import pytest

from aot_slices import pc_dispatch
from native_fixture_build import NativeProgram, ROOT, SANITIZERS, SECTIONS, WARNINGS, run_native
from native_compilation_fixture import compilation
from aot_stage import source_block


def test_native_capture_source(tmp_path):
    folder=os.environ.get('AT1_GENERATED')
    elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
    if not folder or not elf.is_file():pytest.skip('requires authenticated retail AT1_GENERATED and AT1_ELF')
    raw=Path(folder)
    native=compilation(raw=raw,elf=elf).files
    code=''
    spans=[]
    for unit,first,last,suffix in [('0081',0x306630,0x306f20,'fan'),('0020',0x182cb8,0x183224,'surface')]:
        name=f'unit_{unit}.cpp'
        old=(raw/name).read_text();new=native[name].decode('ascii')
        spans.extend((name,value,first,last) for name,value in [(f'retail_{suffix}',old),(f'native_{suffix}',new)])
    sdk=(raw/'unit_008F.cpp').read_text()
    spans.extend([('retail_sdk',sdk,0x33d6e0,0x33d9d0),('retail_size',sdk,0x33efc0,0x33f088),
                  ('retail_mode',sdk,0x33d180,0x33d190),
                  ('retail_rectangle',(raw/'unit_0004.cpp').read_text(),0x1119f0,0x111b00)])
    for name,value,first,last in spans:
        part=source_block(value,first,last)
        dispatch=pc_dispatch(part, 'throw std::runtime_error("unexpected curve continuation");')
        code+=f'void {name}(Cpu &c,unsigned depth){{const auto pc=c.pc&~kUnwind;\n{dispatch}\n{part}}}\n'
    (tmp_path/'capture_authors.inc').write_text(code)
    binary=NativeProgram(
        (Path(__file__).with_name('native_capture_source_cpu.cpp'),),
        includes=(tmp_path, 'native', 'upstream/runtime/runtime/include'),
        flags=('-O1', '-g', '-ffp-contract=off', *WARNINGS, '-Wno-misleading-indentation',
               '-Wno-unused-label', '-Wno-unused-parameter', *SECTIONS, *SANITIZERS),
        link=('-Wl,--gc-sections',), compiler='g++',
    ).build(tmp_path/'capture-source')
    run_native(binary, elf, timeout=60, environment={'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})
