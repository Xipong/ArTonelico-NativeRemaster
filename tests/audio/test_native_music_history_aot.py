"""Run the retail ADX predictor history callbacks independently of playback."""

import os
from pathlib import Path
import shlex
import subprocess
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from adx_original_history import extract_history

ROOT = Path(__file__).resolve().parents[2]

FIXTURE = r'''#include "ps2/cpu.hpp"
#include <array>
#include <cassert>
#include <cstring>
#include <stdexcept>

namespace proof {
using namespace ps2;
std::array<std::uint8_t, 0x1000> memory{};
template<class T> T load(unsigned address) {
    assert(address <= memory.size() - sizeof(T));
    T value;
    std::memcpy(&value, memory.data() + address, sizeof(T));
    return value;
}
template<class T> void store(unsigned address, T value) {
    assert(address <= memory.size() - sizeof(T));
    std::memcpy(memory.data() + address, &value, sizeof(T));
}
auto ld16(unsigned address) { return load<std::uint16_t>(address); }
auto ld32(unsigned address) { return load<std::uint32_t>(address); }
auto ld64(unsigned address) { return load<std::uint64_t>(address); }
void st16(unsigned address, std::uint16_t value) { store(address, value); }
void st64(unsigned address, std::uint64_t value) { store(address, value); }
void set32(Reg128 &reg, std::uint32_t value) { reg.sd[0] = static_cast<std::int32_t>(value); }
bool preempt(Cpu &) { throw std::runtime_error("unexpected preemption inside history callback"); }
}
#include "original_history.inc"

int main() {
    using namespace proof;
    constexpr unsigned track = 0x100, decoder = 0x200, job = 0x400, stack = 0x800, done = 0xc00;
    constexpr std::array<unsigned, 7> job_fields{52, 54, 56, 40, 44, 42, 46};
    constexpr std::array<std::uint16_t, 7> history{0x8001, 0xffff, 0x1234, 0x8000, 0x7fff, 0x4444, 1};
    store<std::uint32_t>(track + 4, decoder);
    store<std::uint32_t>(decoder + 8, job);
    for (unsigned index = 0; index < history.size(); ++index)
        st16(job + job_fields[index], history[index]);

    const auto invoke = [&](unsigned operation) {
        Cpu cpu{};
        set32(cpu.r[4], track);
        set32(cpu.r[29], stack);
        set32(cpu.r[31], done);
        cpu.budget = 100000;
        history_original::unit_00A8(cpu, operation, 0);
        assert(cpu.pc == done && cpu.r[29].w[0] == stack);
    };
    invoke(298);
    for (unsigned index = 0; index < history.size(); ++index) {
        assert(ld16(decoder + 166 + index * 2) == history[index]);
        st16(job + job_fields[index], 0x5555);
    }
    invoke(299);
    for (unsigned index = 0; index < history.size(); ++index)
        assert(ld16(job + job_fields[index]) == history[index]);
}
'''


def test_original_loop_predictor_history(tmp_path):
    raw, elf = os.environ.get('AT1_GENERATED'), os.environ.get('AT1_ELF')
    if not raw or not elf:
        pytest.skip('requires private pinned AT1_GENERATED and AT1_ELF')

    history = tmp_path / 'original_history.inc'
    extract_history(raw, elf, history)
    fixture = tmp_path / 'history.cpp'
    fixture.write_text(FIXTURE)
    executable = tmp_path / 'history'
    command = [
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1',
        '-fsanitize=undefined', '-fno-sanitize-recover=all',
        '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
        fixture, '-o', executable,
    ]
    subprocess.run(command, check=True, timeout=60)
    subprocess.run([executable], check=True, timeout=30)

    # A misplaced older left-channel predictor must fail even if another
    # field receives the original input during the same restore.
    source = history.read_text()
    field = 'st16((c.r[4].w[0] + 44u),'
    assert field in source
    history.write_text(source.replace(field, 'st16((c.r[4].w[0] + 40u),', 1))
    subprocess.run(command, check=True, timeout=60)
    result = subprocess.run([executable], capture_output=True, timeout=30)
    assert result.returncode != 0
