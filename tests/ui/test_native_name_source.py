"""Actual retail name owner -> native painter; deterministic synthetic font."""
import hashlib
import re

import pytest
from aot_slices import block
from native_compilation_fixture import compilation, emit_features
from native_fixture_build import NativeProgram, ROOT, SANITIZERS, SECTIONS, run_native
from native_ui_text_build import ui_text_sources
from retail_test_inputs import private_path

RUNTIME = 'upstream/runtime/runtime/include'


@pytest.fixture(scope='module')
def elf():
    path = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
    if not path or not path.is_file():
        pytest.skip('requires authenticated retail AT1_ELF')
    assert hashlib.sha256(path.read_bytes()).hexdigest() == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    return path


def test_native_name_source(tmp_path, elf):
    binary = NativeProgram(
        ('tests/ui/native_name_source_cpu.cpp', *ui_text_sources(ROOT)), includes=('native', RUNTIME),
        flags=('-O1', '-g', *SECTIONS, *SANITIZERS), link=('-Wl,--gc-sections',), compiler='g++',
    ).build(tmp_path / 'name-source')
    run_native(binary, elf, timeout=60, environment={'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})


def producer(elf, unit):
    generated = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_WIDE_GENERATED', 'AT1_GENERATED')
    if not generated or not (generated / unit).is_file():
        pytest.skip('requires authenticated retail ELF and AOT')
    return compilation('text', elf=elf)


def run_probe(tmp_path, name, source, *args):
    probe = tmp_path / (name + '.cpp')
    probe.write_text(MEMORY + source)
    program = NativeProgram((probe,), includes=(RUNTIME, 'tests'), flags=('-O1',), compiler='g++', timeout=60)
    run_native(program.build(tmp_path / name), *args, timeout=20)


def test_retail_style_one_name_producer(tmp_path, elf):
    unit = 'unit_0010.cpp'
    source = producer(elf, unit).original[unit]
    assert hashlib.sha256(source).hexdigest() == '634abf9c0b1ce179dc84736c1c1f9a7dcaf2262cb73a351585023e70f1450c61'
    body = block(source.decode(), 0x140064, 0x14021c)
    assert set(re.findall(r'goto (L_[0-9A-F]+);', body)) <= set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
    run_probe(tmp_path, 'style-one', STYLE_ONE.replace('/* original producer */', body), elf)


def test_retail_type25_frame_consumes_native_width(tmp_path, elf):
    unit = 'unit_0005.cpp'
    files, metadata = emit_features(producer(elf, unit), elf, ('name_text',))
    body = block(files[unit].decode(), 0x117d78, 0x117dec)
    assert metadata['name_text']['hooks']['00117DA4']['event'] == 'load'
    assert body.count('ps2::at1_name_text::frame_width_pixels(') == 1
    run_probe(tmp_path, 'type25-width', TYPE25.replace('/* original type-25 producer */', body))


MEMORY=r'''
#include "ps2/generated.hpp"
#include <cassert>
#include <fstream>
#include <iterator>
#include <vector>
#define AT1_FIXTURE_ABORT_MMIO
#include "fixtures/ee_ram_only.hpp"
namespace ps2 {
'''

STYLE_ONE=r'''
constexpr unsigned slot=0xc3fb98, stack=0x1e00000, caller=0x12345678, fixed_panel=0x4179f0, name=0x417ab0;
unsigned calls{};
namespace at1_text {
bool observe(Cpu &,std::uint32_t pc){assert(pc==0x1401e0);return false;}
}
void unit_0006(Cpu &c,std::uint32_t entry,std::uint32_t) {
    assert(entry==77 && c.r[31].w[0]==0x1401ec && c.r[5].w[0]==fixed_panel);
    assert(ld32(name)==0x40ff80 && ld16(name+4)==159 && ld16(name+6)==17 && ld32(name+12)==0);
    assert(ld16(name+8)==ld16(slot+42)-1);
    ++calls;c.pc=c.r[31].w[0];
}
void unit_0004(Cpu &c,std::uint32_t entry,std::uint32_t) {
    assert(entry==255 && c.r[4].w[0]==128);c.pc=c.r[31].w[0];
}
void source(Cpu &c,std::uint32_t depth) {
    goto L_00140064;
/* original producer */
}
}
int main(int argc,char **argv) {
    using namespace ps2;
    assert(argc==2);std::ifstream input(argv[1],std::ios::binary);
    const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    assert(elf.size()==9974324);std::memcpy(g_ram+0x100000,elf.data()+4096,elf.size()-4096);
    for(unsigned id:{1u,140u,165u})for(bool portrait:{false,true}) {
        st8(slot+18,1);st16(slot+28,100);st16(slot+42,id);
        st16(slot+44,portrait?4:0);st16(slot+46,portrait?2:0);
        st64(stack+120,caller);
        Cpu c{};c.budget=1000;c.r[17].w[0]=slot+16;c.r[29].w[0]=stack;c.r[19].w[0]=stack+160;
        source(c,0);
        assert(c.pc==caller && c.r[29].w[0]==stack+128);
        assert(ld32(fixed_panel+16)==470 && ld32(fixed_panel+20)==100);
    }
    assert(calls==6);
}
'''

TYPE25=r'''
namespace at1_name_text {
std::uint32_t frame_width_pixels(const Cpu &c,std::uint32_t original) {
    assert(c.r[21].w[0]==0x4177e0 && original==173);
    return 258;
}
}
void source(Cpu &c) {
    goto L_00117D78;
/* original type-25 producer */
    std::abort();
L_00117E5C:
    return;
}
}
int main() {
    using namespace ps2;
    constexpr unsigned frame=0x4177e0, stack=0x1e00000;
    st32(frame,0x410d80);st32(frame+16,173);
    Cpu c{};c.budget=1000;c.r[21].w[0]=frame;c.r[29].w[0]=stack;
    source(c);
    assert(ld32(stack+1704)==258*16);
    assert(ld32(frame+16)==173);
}
'''
