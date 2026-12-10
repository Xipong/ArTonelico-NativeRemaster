"""Actual retail name owner -> native painter; deterministic synthetic font."""
from pathlib import Path
import hashlib
import os
import shlex
import subprocess
import sys
import pytest
from retail_test_inputs import private_path
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tests'))
from native_ui_text_build import ui_text_sources
from native_compilation_fixture import compilation
GENERATED=private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_WIDE_GENERATED', 'AT1_GENERATED')


def test_native_name_source(tmp_path):
    elf=private_path('retail-files/SLPS_256.04', 'AT1_ELF')
    if elf is None or not elf.is_file():pytest.skip('requires authenticated retail AT1_ELF')
    assert hashlib.sha256(elf.read_bytes()).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    binary=tmp_path/'name-source'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g',
        '-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
        str(ROOT/'tests/ui/native_name_source_cpu.cpp'), *ui_text_sources(ROOT),'-o',str(binary)],check=True,timeout=120)
    subprocess.run([str(binary),str(elf)],check=True,timeout=60,
        env=os.environ|{'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})


def test_retail_style_one_name_producer(tmp_path):
    import re
    import sys

    elf=private_path('retail-files/SLPS_256.04', 'AT1_ELF')
    unit=GENERATED/'unit_0010.cpp' if GENERATED else None
    if elf is None or unit is None or not elf.is_file() or not unit.is_file():
        pytest.skip('requires authenticated retail ELF and AOT')
    assert hashlib.sha256(elf.read_bytes()).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    sys.path.insert(0,str(ROOT/'tools'))
    source=compilation('text',elf=elf).original['unit_0010.cpp'].decode()
    assert hashlib.sha256(source.encode()).hexdigest()=='1e8d3164c7e3be462823609f080ad5c6e70ba72e552fd7f4049e8a383d5407b7'
    body=source[source.index('L_00140064:'):source.index('L_0014021C:')]
    jumps=set(re.findall(r'goto (L_[0-9A-F]+);',body))
    labels=set(re.findall(r'^(L_[0-9A-F]+):',body,re.M))
    assert jumps<=labels
    probe=tmp_path/'style-one.cpp'
    probe.write_text(STYLE_ONE.replace('/* original producer */',body))
    binary=tmp_path/'style-one'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1',
        '-I'+str(ROOT/'upstream/runtime/runtime/include'),str(probe),'-o',str(binary)],check=True,timeout=60)
    subprocess.run([str(binary),str(elf)],check=True,timeout=20)


def test_retail_type25_frame_consumes_native_width(tmp_path):
    import sys

    elf=private_path('retail-files/SLPS_256.04', 'AT1_ELF')
    unit=GENERATED/'unit_0005.cpp' if GENERATED else None
    if elf is None or not elf.is_file() or unit is None or not unit.is_file():
        pytest.skip('requires authenticated retail ELF and AOT')
    sys.path.insert(0,str(ROOT/'tools'))
    from native_compilation_fixture import emit_features
    product=compilation('text',elf=elf)
    files, metadata=emit_features(product, elf, ('name_text',))
    transformed=files['unit_0005.cpp'].decode()
    source=transformed[transformed.index('L_00117D78:'):transformed.index('L_00117DEC:')]
    assert metadata['name_text']['hooks']['00117DA4']['event']=='load'
    assert source.count('ps2::at1_name_text::frame_width_pixels(')==1
    probe=tmp_path/'type25-width.cpp'
    memory_fixture=STYLE_ONE.split('constexpr unsigned slot=')[0]
    probe.write_text(memory_fixture+TYPE25.replace('/* original type-25 producer */',source))
    binary=tmp_path/'type25-width'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1',
        '-I'+str(ROOT/'upstream/runtime/runtime/include'),str(probe),'-o',str(binary)],check=True,timeout=60)
    subprocess.run([str(binary)],check=True,timeout=20)


STYLE_ONE=r'''
#include "ps2/generated.hpp"
#include <cassert>
#include <fstream>
#include <iterator>
#include <vector>
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
#define LOAD(N,T) T slow_ld##N(std::uint32_t){std::abort();}
#define STORE(N,T) void slow_st##N(std::uint32_t,T){std::abort();}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
#undef LOAD
#undef STORE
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
