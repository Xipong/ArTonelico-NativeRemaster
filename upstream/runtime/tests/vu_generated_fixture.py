"""Link generated VU payloads and invoke their registered public functions."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def execute(out: Path, program: str, name: str = 'vu-observed') -> str:
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('clang++') or '')
    if not compiler:
        raise RuntimeError('a Clang C++20 compiler is required')
    source = out.parent / (name + '.cpp')
    source.write_text(BOUNDARIES + program)
    exe = out.parent / name
    result = subprocess.run([
        *compiler, '-std=c++20', '-O1', '-ffp-contract=off',
        '-I' + str(ROOT / 'runtime/include'), *map(str, sorted(out.glob('*.cpp'))),
        str(source), '-o', str(exe),
    ], capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout


BOUNDARIES = r'''
#include "ps2/vu_ops.hpp"
#include <cstdio>
#include <stdexcept>
namespace fixture { std::vector<ps2::vu::Program> programs; }
namespace ps2::vu {
void register_programs(const Program *programs,std::uint32_t count) {
    fixture::programs.insert(fixture::programs.end(),programs,programs+count);
}
void kick(int,std::uint32_t) {throw std::runtime_error("unexpected graphics output");}
std::uint32_t top() {return 0;}
std::uint32_t itop() {return 0;}
std::uint32_t itop(int) {return 0;}
void interpret(int,std::uint32_t) {throw std::runtime_error("unexpected interpreter fallback");}
bool stopped() {return false;}
std::uint64_t vu0_key(std::uint32_t) {return 0;}
void vu0_restart(std::uint32_t) {throw std::runtime_error("unexpected restart");}
}
void register_generated_vu();
'''
