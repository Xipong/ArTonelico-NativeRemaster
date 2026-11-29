"""Private actual HSE same-cel packet proof, no live frame ownership claim."""
import hashlib
import os
from pathlib import Path
import subprocess
import struct
from test_native_animation_timing import ROOT, source_unit, test_real_b01_animation_timing as prepare_assets
from game_source_bindings import ElfImage


def test_real_b01_same_cel_packets(tmp_path):
    prepare_assets(tmp_path)
    elf = Path(os.environ['AT1_ELF']).read_bytes()
    image = ElfImage(elf)
    slots = struct.unpack_from('<26h', elf, image.offset(0x574c88, 52))
    assert slots[:5] == tuple(range(2662, 2667)) and slots[5:] == (0,) * 21
    for i in range(5):
        identity, flags, pointer = struct.unpack_from('<III', elf, 0x46a360 + i * 12)
        assert identity == slots[i]
        assert image.cstring(pointer, 260) == f'anm/B01/b01_{i+1:02d}.tim'.encode() + b'\0'
    source = (ROOT/'tests/native_animation_timing.cpp').read_text().split('#include "animation_consumers.hpp"')[0]
    source += 'namespace ps2 {void st128(unsigned a,const Reg128&v){store(a,v);}}\n'
    source += '''namespace gen {
void unit_0003(Cpu&c,unsigned e,unsigned){if(e!=209&&e!=249&&e!=175&&e!=92&&e!=108)throw std::runtime_error("draw state boundary");c.pc=c.r[31].w[0];}
void unit_0001(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected packet flush");}
void unit_00B2(Cpu&,unsigned,unsigned){throw std::runtime_error("unsupported rotation");}
}\n#include "animation_consumers.hpp"\nnamespace gen {\n'''
    source += source_unit(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/'unit_0009.cpp','0009',0x125c00,0x125e80,'75ed32dfeed44aef50cef2dd3f9547c599f0f0900d711c00cb436eb9ac91e939').replace('void unit_0009(', 'void initialize(', 1)
    source += source_unit(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/'unit_0009.cpp','0009',0x126328,0x126f18,'84146cc968f547e8851091b1697adcc284a2a2f18cd958e0ab82b770ccf78c3c').replace('void unit_0009(', 'void draw(', 1)
    source += '}\n' + (ROOT/'tests/native_animation_packets.cpp').read_text()
    consumers=(tmp_path/'animation_consumers.hpp').read_text().replace('void unit_0009(', 'void advance(',1).replace('void unit_000A(', 'void parse(',1)
    (tmp_path/'animation_consumers.hpp').write_text(consumers)
    source=source.replace('namespace gen {\nvoid unit_0003', 'namespace gen {\nvoid initialize(Cpu&,unsigned,unsigned);void advance(Cpu&,unsigned,unsigned);void parse(Cpu&,unsigned,unsigned);\nstd::uint64_t actor_generation=0;\nvoid unit_0009(Cpu&c,unsigned e,unsigned d){const auto ra=c.r[31].w[0];if(e==119||e==123||e==126)initialize(c,e,d);else advance(c,e,d);if(e==119&&c.pc==ra)++actor_generation; }\nvoid unit_000A(Cpu&c,unsigned e,unsigned d){if(e==200){assert(c.r[5].w[0]==0);set32(c.r[2],0x10000);c.pc=c.r[31].w[0];}else parse(c,e,d); }\nvoid unit_0003')
    cpp=tmp_path/'packets.cpp';cpp.write_text(source);binary=tmp_path/'packets'
    subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests/rendering/effects'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(binary)],check=True)
    subprocess.run([str(binary),str(tmp_path/'B01_01INI.hse'),os.environ['AT1_ELF']],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
