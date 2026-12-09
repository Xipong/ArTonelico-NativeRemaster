"""Compile translator output and observe it through its registered entrypoints."""
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess

ROOT = Path(__file__).resolve().parents[1]

BASE = 0x100000


def elf(words):
    size = 4 * len(words)
    image = bytearray(0x100 + size)
    image[:7] = b'\x7fELF\x01\x01\x01'
    struct.pack_into('<HHIIIIIHHHHHH', image, 16, 2, 8, 1, BASE, 52, 0, 0, 52, 32, 1, 40, 0, 0)
    struct.pack_into('<8I', image, 52, 1, 0x100, BASE, 0, size, size, 5, 4)
    struct.pack_into(f'<{len(words)}I', image, 0x100, *words)
    return bytes(image)


def translate(recompiler, work, name, words, *, env=None):
    source, output = work / f'{name}.elf', work / f'{name}-out'
    source.write_bytes(elf(words))
    result = subprocess.run([recompiler.resolve(), source, '--out', output], capture_output=True,
                            text=True, env={**os.environ, **(env or {})})
    assert result.returncode == 0, result.stderr
    return output


def compile_program(out: Path, program: str, name: str = 'observed') -> Path:
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('clang++') or '')
    if not compiler:
        raise RuntimeError('a Clang C++20 compiler is required to execute translator output')
    source = out.parent / (name + '.cpp')
    source.write_text(BOUNDARIES + program)
    exe = out.parent / name
    result = subprocess.run([
        *compiler, '-std=c++20', '-O2', '-I' + str(ROOT / 'runtime/include'),
        '-I' + str(out), *map(str, sorted(out.glob('*.cpp'))), str(source), '-o', str(exe),
    ], capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    return exe

def execute(out: Path, program: str, name: str = 'observed') -> str:
    result = subprocess.run([str(compile_program(out, program, name))],
                            capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout

BOUNDARIES = r'''
#include "units.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>
void register_generated_code();
namespace fixture {
std::vector<ps2::UnitInfo> units;
std::vector<ps2::ModuleInfo> modules;
ps2::Cpu *active{};
std::uint32_t last_breakpoint{};
std::uint64_t hash=1469598103934665603ull;
void mix(std::uint64_t value) { hash=(hash^value)*1099511628211ull; }
void vector_state(const ps2::Vu0Regs &v) {
    for(const auto &r:v.vf)for(auto word:r.w)mix(word);
    for(auto word:v.acc.w)mix(word);
    for(auto word:v.vi)mix(word);
    mix(v.q);mix(v.p);mix(v.i);mix(v.r);mix(v.mac);mix(v.status);mix(v.clip);mix(v.cmsar0);mix(v.tpc);
}
void cpu_state(const ps2::Cpu &c) {
    for(const auto &r:c.r)for(auto word:r.w)mix(word);
    for(auto word:c.hi.w)mix(word);for(auto word:c.lo.w)mix(word);
    mix(c.sa);mix(c.pc);mix(c.budget);mix(c.base);
    for(auto word:c.f)mix(word);mix(c.facc);mix(c.fcr31);
    vector_state(c.vu0);
    for(auto word:c.cop0)mix(word);for(auto word:c.pcr)mix(word);mix(c.pcr_at);
}
const ps2::UnitInfo *find(std::uint32_t pc) {
    for(const auto &unit:units)
        if(pc>=unit.base&&pc-unit.base<unit.size&&unit.entries[(pc-unit.base)/4])return &unit;
    return nullptr;
}
bool invoke(ps2::Cpu &c,std::uint32_t pc,unsigned depth=0) {
    const auto *unit=find(pc);if(!unit)return false;
    c.pc=pc;active=&c;
    unit->function(c,unit->entries[(pc-unit->base)/4],depth);
    return true;
}
void memory_event(std::uint32_t at) {
    mix(at);
    if(active){mix(active->vu0.status);mix(active->vu0.mac);}
}
}
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
void register_units(const UnitInfo *units,std::uint32_t count) {
    fixture::units.insert(fixture::units.end(),units,units+count);
}
void register_modules(const ModuleInfo *modules,std::uint32_t count) {
    fixture::modules.insert(fixture::modules.end(),modules,modules+count);
}
void dispatch(Cpu &c,std::uint32_t,unsigned depth) {
    if(!fixture::invoke(c,c.pc,depth)){fixture::mix(c.pc);}
}
void call(Cpu &c,std::uint32_t pc,std::uint32_t depth) {c.pc=pc;dispatch(c,0,depth);}
void bad_entry(Cpu &,std::uint32_t) {throw std::runtime_error("invalid registered entry");}
void stop(Cpu &,std::uint32_t,const char *why) {throw std::runtime_error(why);}
void breakpoint(Cpu &c,std::uint32_t pc) {c.pc=pc;fixture::last_breakpoint=pc;fixture::mix(pc);}
void trap(Cpu &c,std::uint32_t pc) {c.pc=pc;fixture::mix(pc);}
void syscall(Cpu &c,std::uint32_t pc) {c.pc=pc;fixture::mix(pc);}
std::uint32_t slow_ld32(std::uint32_t at) {fixture::memory_event(at);return 0x10203040;}
void slow_st32(std::uint32_t at,std::uint32_t value) {fixture::memory_event(at);fixture::mix(value);}
void slow_ld128(std::uint32_t at,Reg128 &r) {fixture::memory_event(at);r={};}
void slow_st128(std::uint32_t at,const Reg128 &r) {fixture::memory_event(at);for(auto w:r.w)fixture::mix(w);}
std::uint32_t cfc2(Cpu &c,std::uint32_t reg) {
    const auto value=reg==16?c.vu0.status:reg==17?c.vu0.mac:reg==18?c.vu0.clip:0;
    fixture::mix(reg);fixture::mix(value);return value;
}
void vcallms(Cpu &c,std::uint32_t address) {fixture::mix(address);fixture::vector_state(c.vu0);}
bool vu0_busy(Cpu &) {return false;}
void vu0_wait(Cpu &c) {fixture::vector_state(c.vu0);}
std::uint8_t *vu0_data() {return g_spr;}
}
'''
