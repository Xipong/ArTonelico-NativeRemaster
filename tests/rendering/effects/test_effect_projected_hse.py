"""Direct and 2D HSE geometry against pinned retail writers; no RPK inputs."""
from hashlib import sha256
import os
from pathlib import Path
import re
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]
ENGINE = ROOT / 'upstream/runtime/engine'


def retail_trig_slices(generated):
    """Pinned retail definitions for a fixture's existing gen namespace."""
    from test_native_animation_timing import source_unit
    generated = Path(generated)
    trig = source_unit(generated / 'unit_00B2.cpp', '00B2', 0x3cae98, 0x3cb018,
                       'df4c8c80bb944abe2ae1a6a7b90b7f4fc9ee41cb51f75d1d32860128653da5a4')
    kernels = ((0x3cdec0, 0x3ce258, 'reduction', 'd497e16afc9d049aebd42c36905e17151dbf7bae3223eabd44a0c43da7f6c18d'),
               (0x3cf198, 0x3cf2e8, 'cosine', 'b6c0e169a680ff28814c281748e2e11e0ff29f141511e551de73e98a469c292e'),
               (0x3cfb08, 0x3cfc00, 'sine', '4c532e84d571ab565878998e9f10220b96bec73a29b7a2a58f74acaf77db392a'))
    helpers = ''.join(source_unit(generated / 'unit_00B3.cpp', '00B3', start, end, digest)
        .replace('void unit_00B3(Cpu&c,unsigned entry,unsigned depth)',
                 f'void {name}(Cpu&c,unsigned entry,[[maybe_unused]] unsigned depth)', 1)
        for start, end, name, digest in kernels)
    return 'void unit_00B2(Cpu&,unsigned,unsigned);\nvoid unit_00B3(Cpu&,unsigned,unsigned);\n' + trig + helpers + '''
void unit_00B3(Cpu &c,unsigned entry,unsigned depth) {
    if (entry==171) reduction(c,entry,depth);
    else if (entry==327) cosine(c,entry,depth);
    else if (entry==362) sine(c,entry,depth);
    else throw std::runtime_error("unexpected projected HSE trig kernel");
}
'''


def prepare_projected_hse_retail(tmp_path):
    elf, generated = os.getenv('AT1_ELF'), os.getenv('AT1_SYSTEM_MENU_GENERATED')
    if not elf or not generated:
        if os.getenv('GITHUB_ACTIONS') or os.getenv('AT1_REQUIRE_AOT'):
            pytest.fail('projected HSE comparison requires pinned retail ELF/AOT')
        pytest.skip('requires private pinned retail ELF/AOT')
    sys.path.insert(0, str(ROOT / 'tools'))
    from rendering.effects.retail_author import UNIT_PINS, authenticate_elf
    authenticate_elf(Path(elf).read_bytes())
    generated = Path(generated)
    pins = {**UNIT_PINS, 'unit_000A.cpp': '8d528cccc6833abaae878ccb6eeadb0a86068796f5fef5a7930f662890de675b'}

    def unit(n, spans):
        name = f'unit_{n:04X}.cpp'
        source = (generated / name).read_bytes()
        assert sha256(source).hexdigest() == pins[name]
        source = source.decode('ascii')
        blocks = ''
        for start, end in spans:
            first = source.index(f'\nL_{start:08X}:\n') + 1
            last = source.index(f'\nL_{end:08X}:\n') + 1 if end else source.rindex('\n}\n\n}')
            blocks += source[first:last]
        labels = set(re.findall(r'^L_([0-9A-F]{8}):', blocks, re.M))
        assert not set(re.findall(r'goto L_([0-9A-F]{8})', blocks)) - labels
        cases = [(slot, pc) for slot, pc in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});', source)
                 if pc in labels]
        for pc, count in ((0x127e40, 2), (0x128144, 4), (0x1284f8, 4)):
            label = f'L_{pc:08X}:\n'
            if label in blocks:
                blocks = blocks.replace(label, label + f'    local_geometry(c,{count});\n')
        for pc, count in ((0x126790, 2), (0x126abc, 4),
                          (0x127f08, 2), (0x128210, 4), (0x1285c0, 4)):
            label = f'L_{pc:08X}:\n'
            if label in blocks:
                blocks = blocks.replace(label, label + f'    packets.push_back({{c.r[13].w[0],{count}}});\n')
        return f'void unit_{n:04X}(Cpu&c,unsigned entry,unsigned depth){{\nswitch(entry){{\n' + ''.join(
            f'case {slot}:goto L_{pc};\n' for slot, pc in cases) + \
            'default:throw std::runtime_error("unexpected projected HSE entry");}\n' + blocks + \
            'throw std::runtime_error("projected HSE fallthrough");}\n'

    author = unit(9, ((0x126328, 0x126f18), (0x127abc, None))) + \
        unit(10, ((0x128000, 0x1287d8), (0x128f2c, 0x12903c)))
    # The retail runtime's billboard camera preparation (0x1302e4, kinds 1/4).
    camera_unit = (generated / 'unit_000C.cpp').read_bytes()
    assert sha256(camera_unit).hexdigest() == '0cdb320001361f4c284a4b169fb4998122697429742410763670cd10bacae09f'
    camera_unit = camera_unit.decode('ascii')
    first = camera_unit.index('\nL_00130364:\n') + 1
    last = camera_unit.index('\nL_00130438:\n') + 1
    author += 'void prepare_world(Cpu &c){\n' + camera_unit[first:last] + '}\n'
    prefix = (ROOT / 'tests/native_animation_timing.cpp').read_text().split('#include "animation_consumers.hpp"')[0]
    (tmp_path / 'effect_projected_hse_retail.inc').write_text(prefix + '''
#include "ps2/vu.hpp"
namespace ps2 {
void ld128(unsigned a,Reg128 &v) { v=load<Reg128>(a); }
void st128(unsigned a,const Reg128 &v) { store(a,v); }
}
namespace gen {
struct Local { unsigned part,count; std::array<Reg128,4> corners; };
std::vector<Local> locals;
std::vector<std::pair<unsigned,unsigned>> packets;
void local_geometry(Cpu &c,unsigned count) {
    Local value{c.r[19].w[0],count,{}};
    for (unsigned i=0;i<count;++i) value.corners[i]=load<Reg128>(c.r[29].w[0]+64+16*i);
    locals.push_back(value);
}
void unit_00B2(Cpu&,unsigned,unsigned);
void unit_00B3(Cpu&,unsigned,unsigned);
void unit_0003(Cpu &c,unsigned entry,unsigned) {
    assert(entry==92 || entry==108 || entry==175 || entry==209 || entry==249);
    c.pc=c.r[31].w[0];
}
void unit_0001(Cpu&,unsigned,unsigned) { throw std::runtime_error("unexpected projected HSE writer flush"); }
void unit_0090(Cpu &c,unsigned entry,unsigned) {
    assert(entry==165);
    for (unsigned col=0;col<4;++col) for (unsigned row=0;row<4;++row)
        st32(c.r[4].w[0]+16*col+4*row,col==row ? 0x3f800000 : 0);
    c.pc=c.r[31].w[0];
}
''' + author + retail_trig_slices(generated) + '}\n', encoding='ascii')
    return elf


def test_projected_hse_retail(tmp_path):
    elf = prepare_projected_hse_retail(tmp_path)
    binary = tmp_path / 'projected-hse'
    subprocess.run([
        os.getenv('AT1_EFFECT_TRACE_CXX', os.getenv('CXX', 'clang++')), '-std=c++20', '-O1', '-UNDEBUG',
        '-ffp-contract=off', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
        '-I', ENGINE / 'include', '-I', ENGINE.parent / 'runtime/include', '-I', ENGINE.parent / 'host',
        '-I', tmp_path, ROOT / 'tests/rendering/effects/effect_projected_hse_cpu.cpp', ENGINE / 'effect_projection.cpp',
        ENGINE / 'hse_geometry.cpp', '-o', binary,
    ], check=True, timeout=90)
    subprocess.run([binary, elf], check=True, timeout=60,
                   env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0'})
