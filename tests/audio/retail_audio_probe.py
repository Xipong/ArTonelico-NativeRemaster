"""Execute pinned audio AOT spans with bounded memory and a private ELF table."""
from functools import lru_cache
import os
from pathlib import Path
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tests'), str(ROOT / 'tools')]
from aot_slices import block
from aot_stage import retail_image, sha
from native_fixture_build import NativeProgram, SANITIZERS, run_native


def original_span(raw, unit, first, last, digest):
    source = (Path(raw) / f'unit_{unit}.cpp').read_text()
    body = block(source, first, last)
    if sha(body.encode()) != digest:
        raise ValueError(f'original source drift: {unit} at {first:08x}')
    return body


def probe(source, table):
    # All callers revalidate their ELF and spans before reusing a result.
    return _execute(source, table, os.environ.get('CXX', 'g++'))


@lru_cache(maxsize=2)
def _execute(source, table, compiler):
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        cpp = root / 'probe.cpp'
        cpp.write_text(MEMORY + source)
        data = root / 'table.bin'
        data.write_bytes(table)
        binary = NativeProgram((cpp,), includes=('upstream/runtime/runtime/include', 'tests'),
                               flags=('-O1', *SANITIZERS), compiler=compiler, compiler_env=None,
                               timeout=60).build(root / 'probe')
        return run_native(binary, data, timeout=15).stdout


MEMORY = r"""
#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>
#include <stdexcept>
#include "ps2/cpu.hpp"
#include "ps2/mmi.hpp"
#include "ps2/fpu.hpp"
namespace ps2 {
std::vector<unsigned char> ram(32*1024*1024);
void set32(Reg128&r,std::uint32_t x){r.sd[0]=static_cast<std::int32_t>(x);}
void fpu_compare(Cpu&c,bool t){c.fcr31=t?(c.fcr31|kFpuCondition):(c.fcr31&~kFpuCondition);}
bool preempt(Cpu&){throw std::runtime_error("unexpected preemption");}
template<class T>T load(unsigned a){assert(a<=ram.size()&&sizeof(T)<=ram.size()-a);T v;std::memcpy(&v,&ram[a],sizeof v);return v;}
template<class T>void store(unsigned a,T v){assert(a<=ram.size()&&sizeof(T)<=ram.size()-a);std::memcpy(&ram[a],&v,sizeof v);}
auto ld8(unsigned a){return load<std::uint8_t>(a);}auto ld16(unsigned a){return load<std::uint16_t>(a);}auto ld32(unsigned a){return load<std::uint32_t>(a);}auto ld64(unsigned a){return load<std::uint64_t>(a);}
void st8(unsigned a,std::uint8_t v){store(a,v);}void st16(unsigned a,std::uint16_t v){store(a,v);}void st32(unsigned a,std::uint32_t v){store(a,v);}void st64(unsigned a,std::uint64_t v){store(a,v);}
#include "fixtures/scalar_gprs64.inc"
}
namespace gen {using namespace ps2;constexpr unsigned kMaxDepth=192,kUnwind=1;
"""
