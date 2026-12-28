"""EE ELF discovery and the generated switch through the real static registry."""
import os
from pathlib import Path
import re
import shlex
import shutil
import struct
import subprocess

import pytest
from native_fixture_build import runtime_core

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime'
BASE, TABLE = 0x10000, 0x1FFFC
JR, FIRST, LAST = BASE + 0x24, BASE + 0x60, BASE + 0x4010
SPLIT_JR = BASE + 0x38
SCALE_DELAY_JR = BASE + 0x20
HOP_JR = BASE + 0x2C


def elf_fixture(path, fault=None, split=False, variant='inline'):
    code = bytearray(0x4070)
    data = struct.pack('<4I', BASE + 0xA0, FIRST, LAST, BASE + 0xC0)
    if fault in ('nonexec', 'outside_text', 'misaligned'):
        second = LAST + 1 if fault == 'misaligned' else BASE + 0x4060
        data = struct.pack('<4I', BASE + 0xA0, FIRST, second, BASE + 0xC0)
    if fault == 'truncated':
        data = data[:8]  # second slot exists only in zero-fill, not in the ELF
    if fault == 'inline_pointer_entry':
        data = struct.pack('<I', BASE + 0x10) + data[4:]
    if fault in ('hop_pointer_entry', 'split_delay_entry'):
        data = struct.pack('<I', BASE + 0x18) + data[4:]
    if variant == 'nested':
        data += struct.pack('<2I', BASE + 0x200, BASE + 0x240)

    def emit(pc, *words):
        struct.pack_into(f'<{len(words)}I', code, pc - BASE, *words)

    emit(BASE,
         0x248EFFF9,  # addiu t6,a0,-7
         0x2DCF0002,  # sltiu t7,t6,2
         0x11E0000D,  # beq t7,zero,default (0x10040)
         0, 0x000E7880 if fault != 'wrong_scale' else 0x000E78C0,
         0x3C0E0002,  # lui t6,2
         0x25CEFFFC,  # addiu t6,t6,-4 (signed low half)
         0x01EE7821,  # addu t7,t7,t6
         0x8DEF0000,  # lw t7,0(t7)
         0x01E00008,  # jr t7
         0x24C60001)  # delay slot increments a2 exactly once
    if split:
        code[:0x40] = bytes(0x40)
        emit(BASE,
             0x248EFFF9,  # addiu t6,a0,-7
             0x08004007,  # j guard (0x1001c)
             0x2DCF0002,  # sltiu t7,t6,2 in the remote J delay slot
             0, 0,
             0x08004010, 0,  # preceding case terminates: no physical fall-through
             0x11E00008,  # beq t7,zero,default (0x10040)
             0x25C8FFFE,  # addiu t0,t6,-2 (default index)
             0x000E7880,  # sll t7,t6,2
             0x3C080002, 0x2508FFFC,  # lui/addiu t0,table
             0x01E87821, 0x8DEF0000,  # addu/lw t7
             0x01E00008, 0x24C60001)  # jr and its delay slot
        if fault == 'split_missing_bound':
            emit(BASE + 8, 0)
        if fault == 'split_wrong_bound_reg':
            emit(BASE + 8, 0x2C8F0002)
        if fault == 'split_index_clobber':
            emit(BASE + 0x20, 0x25CEFFFE)
        if fault == 'split_fallthrough':
            emit(BASE + 0x14, 0)
    if variant == 'likely':
        # The out-of-range branch executes the slot; the table path annuls it.
        emit(BASE + 8, 0x51E0000D, 0x25CEFFFE)
    if variant == 'scale-delay':
        code[:0x30] = bytes(0x30)
        emit(BASE, 0x248EFFF9, 0x2DCF0002,
             0x51E0000D if fault == 'scale_delay_likely' else 0x11E0000D,
             0x000E7880, 0x3C0E0002, 0x25CEFFFC,
             0x01EE7821, 0x8DEF0000, 0x01E00008, 0x24C60001)
    if variant == 'hop':
        code[:0x34] = bytes(0x34)
        emit(BASE, 0x248EFFF9, 0x2DCF0002,
             0x15E00003, 0x25C80001,  # bne t7,zero,scale; keeps the index
             0x08004010, 0x24E70001,  # j default; distinct delay slot
             0x000E7880, 0x3C0E0002, 0x25CEFFFC,
             0x01EE7821, 0x8DEF0000, 0x01E00008, 0x24C60001)
        if fault == 'hop_signed_bound':
            emit(BASE + 4, 0x29CF0002)  # slti: negative indices can pass
        if fault == 'hop_index_clobber':
            emit(BASE + 0x0C, 0xDFAE0000)  # ld t6,0(sp) in the BNE slot
        if fault == 'hop_fallback_reenters':
            emit(BASE + 0x10, 0x08004006)
    if variant == 'other-load':
        emit(BASE, 0x648EFFF9)  # daddiu instead of addiu before the bound
        emit(BASE + 12, 0x25C80001)  # independent ALU operation in the guard slot
        emit(BASE + 0x20, 0x8DED0000, 0x01A00008)  # lw t5,0(t7); jr t5
    if fault == 'annulled_bound':
        emit(BASE, 0x5004000F)  # beql zero,a0,default can annul the SLTIU
    if fault == 'index_clobber':
        emit(BASE + 12, 0xDFAE0000)  # ld t6,0(sp) after the bound check
    if fault == 'negative_bound':
        emit(BASE + 4, 0x2DCFFFFF)
    if fault == 'unreached':
        emit(BASE, 0x08004010, 0)  # jump to default, skipping the rest
    emit(BASE + 0x40, 0x24020099, 0x03E00008, 0)
    if fault == 'split_second_predecessor':
        emit(BASE + 0x40, 0x08004007, 0)
    if fault == 'split_interior_entry':
        emit(BASE + 0x40, 0x08004009, 0)
    if fault == 'inline_guard_bypass':
        emit(BASE + 0x40, 0x08004002, 0)
    if fault == 'hop_direct_entry':
        emit(BASE + 0x40, 0x08004006, 0)  # a second edge to scale
    if fault == 'inline_interior_entry':
        emit(BASE + 0x40, 0x08004004, 0)
    for target, value in [(FIRST, 0x11), (LAST, 0x22), (BASE + 0xA0, 0x33), (BASE + 0xC0, 0x44)]:
        # The linear weak-candidate walk rejects this valid case: it explores
        # the impossible fall-through of an unconditional beq into an invalid word.
        emit(target, 0x10000003, 0x24A50001, 0x74000000, 0,
             0x24020000 | value, 0x03E00008, 0)
    if variant == 'nested':
        # FIRST's unconditional branch skips an invalid word. Only admitting
        # FIRST through its parent table exposes this second switch.
        emit(FIRST + 16, 0x248EFFF9, 0x2DCF0002, 0x11E00011, 0,
             0x000E7880, 0x3C0E0002, 0x25CE0008,
             0x01EE7821, 0x8DEF0000, 0x01E00008, 0)
        for target in (BASE + 0x200, BASE + 0x240):
            emit(target, 0x10000003, 0x24A50001, 0x74000000, 0,
                 0x24020044, 0x03E00008, 0)
    emit(BASE + 0x4060, 0x24020077, 0x03E00008, 0)

    note = b'\0.text\0.shstrtab\0'
    raw = bytearray(0x5000)
    raw[:16] = b'\x7fELF\x01\x01\x01'.ljust(16, b'\0')
    nonexec = fault == 'nonexec'
    struct.pack_into('<HHIIIIIHHHHHH', raw, 16, 2, 8, 1, BASE, 52, 0x4300, 0, 52, 32, 3 if nonexec else 2, 40, 3, 2)
    exec_size = 0x4060 if nonexec else len(code)
    struct.pack_into('<8I', raw, 52, 1, 0x100, BASE, BASE, exec_size, exec_size, 5, 4)
    struct.pack_into('<8I', raw, 84, 1, 0x4200, TABLE - 4, TABLE - 4, len(data), max(16, len(data)), 4, 4)
    if nonexec:
        # Decodable and in the declared .text extent, but not in an executable PT_LOAD.
        struct.pack_into('<8I', raw, 116, 1, 0x4160, BASE + 0x4060, BASE + 0x4060, 16, 16, 4, 4)
    # Section headers/names follow the code rather than overlap it.
    struct.pack_into('<10I', raw, 0x4328, 1, 1, 6, BASE, 0x100, len(code) if nonexec else 0x4050, 0, 0, 4, 0)
    struct.pack_into('<10I', raw, 0x4350, 7, 3, 0, 0, 0x4400, len(note), 0, 0, 1, 0)
    raw[0x100:0x100+len(code)] = code
    raw[0x4200:0x4200+len(data)] = data
    raw[0x4400:0x4400+len(note)] = note
    path.write_bytes(raw)


@pytest.fixture(scope='module')
def toolchain(tmp_path_factory):
    compiler = shlex.split(os.environ.get('AT1_AOT_CXX') or shutil.which('clang++') or '')
    if not compiler:
        pytest.skip('clang++ required for generated tail calls')
    out = tmp_path_factory.mktemp('ee-jump-table') / 'eerecomp'
    src = runtime_core() / 'recomp'
    subprocess.run([*compiler, '-std=c++20', '-O1', '-I', RUNTIME/'runtime/include', '-I', runtime_core()/'runtime/include',
                    *(src/f'{name}.cpp' for name in ('main', 'r5900', 'elf', 'analysis', 'codegen')),
                    '-o', out], check=True, timeout=120)
    return compiler, out


@pytest.mark.parametrize("option, diagnostic", [
    ("--overlays", "usage:"),
    ("--entries", "invalid EE entry: 00100000:0"),
])
def test_static_translator_rejects_module_inputs(toolchain, tmp_path, option, diagnostic):
    _, translator = toolchain
    elf = tmp_path / "input.elf"
    elf_fixture(elf)
    entries = tmp_path / "entries"
    entries.write_text("00100000:0\n")
    output = tmp_path / "generated"
    result = subprocess.run([translator, elf, option, entries if option == "--entries" else tmp_path,
                             "--out", output], capture_output=True, text=True, timeout=30)
    assert result.returncode != 0 and diagnostic in result.stderr
    assert not output.exists()


def test_repeated_emission_preserves_only_exact_products(toolchain, tmp_path):
    _, translator = toolchain
    elf, plan, output = tmp_path / 'input.elf', tmp_path / 'plan.tsv', tmp_path / 'generated'
    elf_fixture(elf)
    output.mkdir()
    # Give every candidate a distinct numeric stem on case-insensitive hosts.
    alphabet = '0123456789ABCDEFabcdefGZgz_-Я'
    neighbors = [f'unit_{index:03X}{char}.cpp' for index, char in enumerate(alphabet, start=256)]
    neighbors += ['unit_A12F.cpp', 'unit_0G33.cpp', 'unit_01234.cpp', 'unit_123.cpp',
                  'unit_0123.cpp.bak', 'unit_0123Xcpp', 'user.cpp', 'юзер.cpp']
    for name in neighbors:
        (output / name).write_text('user')

    def emit(header):
        plan.write_text(f'at1-native-plan-v1\ninclude\t00010000\t248EFFF9\t{header}\n')
        subprocess.run([translator, elf, '--native-plan', plan, '--out', output], check=True, timeout=30)

    emit('first.hpp')
    for name in neighbors:
        if re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', name):
            assert not (output / name).exists()
        else:
            assert (output / name).read_text() == 'user'
    unit = output / 'unit_0000.cpp'
    first = unit.read_bytes()
    assert first.startswith(b'#include "first.hpp"')
    os.utime(unit, (1_600_000_000, 1_600_000_000))
    stamp = unit.stat().st_mtime_ns
    emit('first.hpp')
    assert unit.stat().st_mtime_ns == stamp and unit.read_bytes() == first

    # Identical size; only the late-bound include prefix changes.
    emit('other.hpp')
    expected = first.replace(b'first.hpp', b'other.hpp', 1)
    assert unit.read_bytes() == expected
    # Same prefix and size; this time only the generated body is different.
    unit.write_bytes(expected[:-2] + b'!!')
    emit('other.hpp')
    assert unit.read_bytes() == expected


def test_zero_register_moves_and_implicit_dispatch_tail(toolchain, tmp_path, monkeypatch):
    compiler, translator = toolchain
    monkeypatch.syspath_prepend(str(RUNTIME / 'tests'))
    monkeypatch.setenv('CXX', shlex.join(compiler))
    from ee_generated_fixture import execute, translate

    def daddu(rd, rs, rt):
        return rs << 21 | rt << 16 | rd << 11 | 0x2d

    output = translate(translator, tmp_path, 'moves', [
        daddu(3, 2, 0), daddu(4, 0, 2), daddu(2, 2, 0), daddu(5, 0, 0),
        0x24068000, 0x24077fff, 0x24480000,  # addiu with signed limits and a word copy
        0x03e00008, daddu(9, 2, 0),       # jr ra with a move in the delay slot
    ])
    execute(output, r"""
namespace ps2 { bool preempt(Cpu &) { return false; } }
int main() {
    register_generated_code();
    ps2::Cpu c{};
    c.budget = 100;
    c.r[2].d[0] = 0x1234567880000000ull;
    c.r[3].d[1] = 99;
    c.r[5].d[0] = 1;
    c.r[31].w[0] = 0x200000;
    assert(fixture::invoke(c, 0x100000));
    assert(c.pc == 0x200000 && c.budget == 91);
    for (int i : {2, 3, 4, 9}) assert(c.r[i].d[0] == 0x1234567880000000ull);
    assert(c.r[3].d[1] == 99 && c.r[5].d[0] == 0);
    assert(c.r[6].sd[0] == -32768 && c.r[7].sd[0] == 32767);
    assert(c.r[8].d[0] == 0xffffffff80000000ull);
    assert(!fixture::find(0x103ffc));
}
""")


def call_fixture(tmp_path):
    elf = tmp_path / 'native.elf'
    elf_fixture(elf)
    image = bytearray(elf.read_bytes())
    struct.pack_into('<2I', image, 0x100 + 0x3ffc, 0x08004010, 0x24c60001)
    struct.pack_into('<11I', image, 0x200,
        0x03e0f02d, 0x0c004060, 0x03e0202d, 0x24a50001,
        0x54c00003, 0x24e70001, 0x25080001, 0x25290001,
        0x03c0f82d, 0x03e00008, 0x254a0001)
    struct.pack_into('<3I', image, 0x280, 0x240200aa, 0x03e00008, 0)
    elf.write_bytes(image)
    entries = tmp_path / 'entries.txt'
    entries.write_text('13ffc\n10100\n')
    return elf, entries


def test_bounded_code_uses_source_edges_and_delay_slots(toolchain, tmp_path):
    compiler, translator = toolchain
    elf, entries = call_fixture(tmp_path)
    plan = tmp_path / 'fixture.tsv'
    target = tmp_path / 'bounded'
    command = [translator, elf, '--entries', entries, '--fixture-plan', plan, '--out', target]
    header = 'at1-fixture-plan-v1\nnamespace\tview\nboundary\tedge\n'
    for rows, reason in (
        ('group\ta\t10101\t1012c', 'unaligned'),
        ('group\ta\t10100\t10108', 'splits a delay slot'),
        ('group\ta\t10100\t1012c\ngroup\ta\t1010c\t10110', 'overlapping'),
        ('group\ta\t10100\t20000', 'outside program'),
        ('group\ta;\t10100\t1012c', 'invalid fixture plan row'),
    ):
        plan.write_text(header + rows + '\n')
        failed = subprocess.run(command, capture_output=True, text=True, timeout=30)
        assert failed.returncode == 1 and reason in failed.stderr
        assert not (target / 'fixture.hpp').exists()
    plan.write_text(header + 'group\tpartial\t10100\t1012c\n'
                    'group\tfull\t10100\t1012c\ngroup\tfull\t10180\t1018c\n'
                    'group\tcrossing\t13ffc\t14004\ngroup\tcrossing\t10040\t1004c\n')
    subprocess.run(command, check=True, timeout=30)
    source = tmp_path / 'bounded.cpp'
    source.write_text(r'''#include "ps2/generated.hpp"
#include <cassert>
namespace ps2 { bool preempt(Cpu &) { std::abort(); } }
int edges;
void edge(ps2::Cpu &c, unsigned pc, unsigned depth) {
    assert(pc == 0x10180 && c.r[4].w[0] == 0x1010c && depth == 1);
    ++edges;
    c.pc = c.r[31].w[0];
}
#include "fixture.hpp"
int main() {
    for (auto routine : {view::full, view::partial}) {
        ps2::Cpu c{};
        c.budget = 100;
        c.r[31].d[0] = 0x4242;
        routine(c, 0, 0);
        assert(c.pc == 0x4242 && c.r[5].w[0] == 1 && c.r[10].w[0] == 1);
        assert(c.r[2].w[0] == (routine == view::full ? 0xaau : 0u));
        assert(c.budget == (routine == view::full ? 86 : 89));
    }
    ps2::Cpu c{};
    c.budget = 100;
    c.r[31].d[0] = 0x4242;
    view::crossing(c, 0x13ffc);
    assert(c.pc == 0x4242 && c.r[6].w[0] == 1 && c.r[2].w[0] == 0x99);
    assert(c.budget == 95 && edges == 1);
}
''')
    exe = tmp_path / 'consumer'
    subprocess.run([*compiler, '-std=c++20', '-O1', '-I', RUNTIME/'runtime/include', '-I', runtime_core()/'runtime/include',
                    '-I', target, source, '-o', exe], check=True, timeout=60)
    subprocess.run([exe], check=True, timeout=10)


def test_native_instruction_plan_preserves_load_abi_delay_slots_and_budget(toolchain, tmp_path):
    compiler, translator = toolchain
    elf, entries = call_fixture(tmp_path)
    rows = [('load', BASE + 0x20, 0x8def0000, 'native_probe::loaded', 'value', 'cpu', 'loaded', 'word:15'),
            ('before', 0x1010c, 0x24a50001, 'native_probe::add<1>', 'floatword:0', 'floatword:1'),
            ('call', 0x10104, 0x0c004060, 'native_probe::called', 'continue', 'cpu', 'pc', 'word:4'),
            ('before', 0x10114, 0x24e70001, 'native_probe::count_selected', 'continue', 'cpu')]
    for pc in (FIRST + 4, LAST + 4, BASE + 0x4000):
        word = 0x24c60001 if pc == BASE + 0x4000 else 0x24a50001
        rows += [('before', pc, word, 'native_probe::before', 'continue', 'cpu', 'symbol:native_probe::Phase::before'),
                 ('after', pc, word, 'native_probe::after', 'continue', 'cpu')]
        register = 6 if pc == BASE + 0x4000 else 5
        rows.append(('instruction', pc, word, 'native_probe::add<1>', f'word:{register}', f'word:{register}'))
        if pc != BASE + 0x4000:
            rows.append(('after', pc, word, 'native_probe::result', 'word:5', 'cpu', 'word:5'))
    plan = tmp_path / 'native.tsv'
    plan.write_text('at1-native-plan-v1\n' + ''.join(
        '\t'.join((kind, f'{pc:08X}', f'{word:08X}', 'native_plan_probe.hpp', *call)) + '\n'
        for kind, pc, word, *call in rows) +
        'range\t00010180\t0001018C\tremove\n' + ''.join(
            f'discard\t{pc:08X}\t{word:08X}\n' for pc, word in
            ((0x1010c, 0x24a50001), (0x10114, 0x24e70001), (0x10128, 0x254a0001))))
    generated = tmp_path / 'generated'
    subprocess.run([translator, elf, '--entries', entries, '--discover-indexed-jump-tables',
                    '--native-plan', plan, '--out', generated], check=True, timeout=30)
    exe = tmp_path / 'native-consumer'
    subprocess.run([*compiler, '-std=c++20', '-O1', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                    '-I', RUNTIME/'runtime/include', '-I', runtime_core()/'runtime/include', '-I', ROOT/'native', '-I', ROOT/'tests/runtime',
                    ROOT/'tests/runtime/native_plan_codegen.cpp', runtime_core()/'runtime/src/dispatch.cpp',
                    *sorted(generated.glob('*.cpp')), '-o', exe], check=True, timeout=90)
    subprocess.run([exe], check=True, timeout=10)


@pytest.mark.parametrize('row,reason', (
    ('before\t00010000\t00000000\tnative_plan_probe.hpp\tnative_probe::before\tcontinue\tcpu', 'opcode mismatch'),
    ('before\t00070000\t00000000\tnative_plan_probe.hpp\tnative_probe::before\tcontinue\tcpu', 'not translated'),
    ('after\t00010008\t11E0000D\tnative_plan_probe.hpp\tnative_probe::before\tcontinue\tcpu', 'simple instruction'),
    ('load\t00010000\t248EFFF9\tnative_plan_probe.hpp\tnative_probe::loaded\tvalue\tcpu\tloaded', 'scalar load value'),
    ('before\t00010000\t248EFFF9\tnative_plan_probe.hpp\tnative_probe::loaded\tcontinue\tloaded', 'outside a load filter'),
    ('before\t00010000\t248EFFF9\tnative_plan_probe.hpp\tnative_probe::before\tcontinue\tcpu\tsymbol:native_probe::Phase()', 'invalid native plan symbol'),
    ('before\t00010000\t248EFFF9\tnative_plan_probe.hpp\tnative_probe::retry\tcall_true:00070000:00010000\tcpu', 'not a live source instruction'),
    ('before\t00010000\t248EFFF9\tnative_plan_probe.hpp\tnative_probe::retry\tcontinue\tcpu\twhen:32:00000000', 'predicate register'),
    ('before\t00010000\t248EFFF9\tnative_plan_probe.hpp\tnative_probe::retry\tcontinue\tcpu\tbudget:0', 'invalid native budget'),
    ('branch\t00010000\t248EFFF9\tnative_plan_probe.hpp\tnative_probe::select_branch\tvalue\tcpu', 'conditional predicate'),
    ('branch\t00010008\t11E0000D\tnative_plan_probe.hpp\tnative_probe::select_branch\tvalue\tcpu\twhen:4:00000000', 'conditional predicate'),
    ('include\t00010000\t00000000\tnative_plan_asset.hpp', 'include opcode mismatch'),
    ('include\t00010000\t248EFFF9\t../native_plan_asset.hpp', 'invalid native include'),
    ('owner\t00010060\t10000003\tnative_plan_probe.hpp\tnative_probe::own\treturn\tcpu', 'owner range'),
    ('instruction\t00010008\t11E0000D\tnative_plan_probe.hpp\tnative_probe::own\tcontinue\tcpu', 'ordinary control and budget'),
    ('range\t00010040\t0001004C\ttrap\nalias\t00010040\t24020099\t00010040', 'concrete replacement'),
    ('discard\t00010008\t11E0000D', 'ordinary control and budget'),
    ('discard\t00010000\t248EFFF9\ndiscard\t00010000\t248EFFF9', 'ordinary control and budget'),
    ('call\t00010008\t11E0000D\tnative_plan_probe.hpp\tnative_probe::called\tcontinue\tcpu', 'one direct call'),
    ('before\t00010000\t248EFFF9\tnative_plan_probe.hpp\tnative_probe::add<1+2>\tcontinue\tcpu', 'invalid native plan binding'),
    ('range\t00010040\t0001004C\tremove\nreplace\t00010040\t24020099\tnative_plan_probe.hpp\tnative_probe::select_resume\tselect:00070000\tcpu', 'distinct live source targets'),
))
def test_native_plan_rejects_unproven_events_before_publication(toolchain, tmp_path, row, reason):
    _, translator = toolchain
    elf = tmp_path / 'native.elf'
    elf_fixture(elf)
    plan = tmp_path / 'native.tsv'
    plan.write_text('at1-native-plan-v1\n' + row + '\n')
    generated = tmp_path / 'generated'
    result = subprocess.run([translator, elf, '--native-plan', plan, '--out', generated],
                            capture_output=True, text=True, timeout=30)
    assert result.returncode == 1 and reason in result.stderr
    assert not generated.exists()


def entry_slots(unit):
    body = re.search(r'entries_[0-9A-F]+\[4096\] = \{(.*?)\};', unit.read_text(), re.S)[1]
    values = [int(value) for value in re.findall(r'\d+', body)]
    assert len(values) <= 4096
    return values + [0] * (4096 - len(values))


def test_native_ranges_preserve_live_entry_ids_and_reject_retired_continuations(toolchain, tmp_path):
    compiler, translator = toolchain
    elf, entries = tmp_path / 'range.elf', tmp_path / 'entries.txt'
    elf_fixture(elf)
    entries.write_text('10070\n10074\n')
    command = [translator, elf, '--entries', entries, '--discover-indexed-jump-tables']
    raw = tmp_path / 'raw'
    subprocess.run([*command, '--out', raw], check=True, timeout=30)
    original = entry_slots(raw / 'unit_0000.cpp')
    for policy in ('trap', 'remove'):
        plan = tmp_path / (policy + '.tsv')
        plan.write_text('at1-native-plan-v1\nrange\t00010060\t0001007C\t' + policy + '\n'
                        'alias\t00010074\t03E00008\t00010060\n'
                        'replace\t00010060\t10000003\tnative_plan_probe.hpp\tnative_probe::replace_case\tguest_return\tcpu\n')
        generated = tmp_path / policy
        subprocess.run([*command, '--native-plan', plan, '--out', generated], check=True, timeout=30)
        expected = original.copy()
        if policy == 'remove':
            expected[0x64 // 4:0x7c // 4] = [0] * ((0x7c - 0x64) // 4)
            expected[0x74 // 4] = original[0x74 // 4]
        assert entry_slots(generated / 'unit_0000.cpp') == expected
        exe = tmp_path / (policy + '-consumer')
        subprocess.run([*compiler, '-std=c++20', '-O1', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                        '-I', RUNTIME/'runtime/include', '-I', runtime_core()/'runtime/include', '-I', ROOT/'native', '-I', ROOT/'tests/runtime',
                        ROOT/'tests/runtime/native_plan_ranges.cpp', runtime_core()/'runtime/src/dispatch.cpp',
                        *sorted(generated.glob('*.cpp')), '-o', exe], check=True, timeout=90)
        subprocess.run([exe, policy], check=True, timeout=10)


def test_native_control_preserves_retry_unwind_and_local_label_identity(toolchain, tmp_path):
    compiler, translator = toolchain
    elf, entries = tmp_path / 'control.elf', tmp_path / 'entries.txt'
    elf_fixture(elf)
    image = bytearray(elf.read_bytes())
    struct.pack_into('<5I', image, 0x140, 0x24e70001, 0x25080001, 0x25290001, 0x03e00008, 0)
    # A scoped direct call and loop: observe both delay slots and resume at
    # the exact PC selected by the original call/branch on suspension.
    struct.pack_into('<9I', image, 0x200, 0x03e0f02d, 0x0c004018, 0x24c60001,
                     0x24e70001, 0x14e8fffe, 0x25290001, 0x03c0f82d, 0x03e00008, 0)
    elf.write_bytes(image)
    entries.write_text('10040\n10060\n10100\n14010\n14020\n')
    rows = (
        ('scope', 0x10104, 0x0c004018, 'watch', 'continue', 'cpu', 'pc'),
        ('scope', 0x10110, 0x14e8fffe, 'watch', 'continue', 'cpu', 'pc'),
        ('before', 0x10040, 0x24e70001, 'retry', 'call_true:00010060:00010040', 'cpu'),
        ('before', 0x10040, 0x24e70001, 'skip_prefix', 'jump_true:00010048', 'cpu'),
        ('before', 0x10048, 0x25290001, 'count_selected', 'continue', 'cpu', 'when:4:00000001'),
        ('before', 0x1004c, 0x03e00008, 'restore_return', 'continue', 'cpu'),
        ('replace', 0x14010, 0x10000003, 'wrapped', 'return', 'cpu', 'call:00010060:00014020', 'budget:3'),
        ('replace', 0x14020, 0x24020022, 'finish_wrapped', 'return', 'cpu'),
    )
    plan = tmp_path / 'control.tsv'
    plan.write_text('at1-native-plan-v1\nrange\t00014010\t0001402C\tremove\n' + ''.join(
        '\t'.join((kind, f'{pc:08X}', f'{word:08X}', 'native_plan_probe.hpp',
                   'native_probe::' + name, *call)) + '\n' for kind, pc, word, name, *call in rows))
    generated = tmp_path / 'generated'
    subprocess.run([translator, elf, '--entries', entries, '--native-plan', plan, '--out', generated],
                   check=True, timeout=30)
    executable = tmp_path / 'native-control'
    subprocess.run([*compiler, '-std=c++20', '-O1', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                    '-I', RUNTIME/'runtime/include', '-I', runtime_core()/'runtime/include', '-I', ROOT/'native', '-I', ROOT/'tests/runtime',
                    ROOT/'tests/runtime/native_plan_control.cpp', runtime_core()/'runtime/src/dispatch.cpp',
                    *sorted(generated.glob('*.cpp')), '-o', executable], check=True, timeout=90)
    subprocess.run([executable], check=True, timeout=10)


@pytest.mark.parametrize('variant', ('branch', 'likely'))
def test_native_branch_predicate_keeps_delay_slot_budget_and_depth(toolchain, tmp_path, variant):
    compiler, translator = toolchain
    elf, entries, plan = (tmp_path / name for name in ('branch.elf', 'entries.txt', 'branch.tsv'))
    elf_fixture(elf)
    image = bytearray(elf.read_bytes())
    branch = 0x50800006 if variant == 'likely' else 0x14800006
    struct.pack_into('<6I', image, 0x140, 0x24e70001, branch, 0x24a50001, 0x24c60001, 0x03e00008, 0)
    struct.pack_into('<3I', image, 0x160, 0x25080001, 0x03e00008, 0)
    elf.write_bytes(image)
    entries.write_text('10040\n')
    result = 'not_value' if variant == 'likely' else 'value'
    plan.write_text('at1-native-plan-v1\n'
                    'after\t00010040\t24E70001\tnative_plan_probe.hpp\tnative_probe::after_setup\tjump_true:00010044\tcpu\n'
                    f'branch\t00010044\t{branch:08X}\tnative_plan_probe.hpp\t'
                    f'native_probe::select_branch\t{result}\tcpu\tpc\tdepth\n')
    generated, executable = tmp_path / 'generated', tmp_path / 'native-branch'
    subprocess.run([translator, elf, '--entries', entries, '--native-plan', plan, '--out', generated], check=True, timeout=30)
    subprocess.run([*compiler, '-std=c++20', '-O1', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                    '-I', RUNTIME/'runtime/include', '-I', runtime_core()/'runtime/include', '-I', ROOT/'native', '-I', ROOT/'tests/runtime',
                    ROOT/'tests/runtime/native_plan_branches.cpp', runtime_core()/'runtime/src/dispatch.cpp',
                    *sorted(generated.glob('*.cpp')), '-o', executable], check=True, timeout=90)
    subprocess.run([executable, variant], check=True, timeout=10)


def test_native_range_owner_preserves_original_entries_across_units(toolchain, tmp_path):
    compiler, translator = toolchain
    elf, entries, plan = (tmp_path / name for name in ('owner.elf', 'entries.txt', 'owner.tsv'))
    elf_fixture(elf)
    image = bytearray(elf.read_bytes())
    struct.pack_into('<3I', image, 0x100 + 0x3ffc, 0x24a50001, 0x03e00008, 0)
    elf.write_bytes(image)
    entries.write_text('10040\n10060\n10064\n10070\n100a0\n100c0\n13ffc\n14010\n')
    plan.write_text('at1-native-plan-v1\n'
                    'owner\t00010060\t10000003\tnative_plan_probe.hpp\tnative_probe::own\treturn\tcpu\tpc\tdepth\tbudget:3\tend:0001007C\n'
                    'owner\t00013FFC\t24A50001\tnative_plan_probe.hpp\tnative_probe::own\treturn\tcpu\tpc\tdepth\tbudget:3\tend:00014008\n'
                    'before\t00010040\t24020099\tnative_plan_probe.hpp\tnative_probe::skip_prefix\tjump_true:00010074\tcpu\n'
                    'range\t000100A0\t000100BC\tremove\n'
                    'replace\t000100A0\t10000003\tnative_plan_probe.hpp\tnative_probe::select_resume\tselect:000100C0,00014010\tcpu\tbudget:3\n'
                    'range\t000100C0\t000100D0\ttrap\n'
                    'transfer\t000100C0\t10000003\t000100D0\tbudget:2\n'
                    'include\t00010060\t10000003\tnative_plan_asset.hpp\n')
    raw, generated, executable = tmp_path / 'raw', tmp_path / 'generated', tmp_path / 'native-owner'
    command = [translator, elf, '--entries', entries, '--discover-indexed-jump-tables']
    subprocess.run([*command, '--out', raw], check=True, timeout=30)
    subprocess.run([*command, '--native-plan', plan, '--out', generated], check=True, timeout=30)
    for unit in ('unit_0000.cpp', 'unit_0001.cpp'):
        original = entry_slots(raw / unit)
        if unit == 'unit_0000.cpp':
            original[0xa4//4:0xbc//4] = [0] * ((0xbc-0xa4)//4)
        assert original == entry_slots(generated / unit)
    subprocess.run([*compiler, '-std=c++20', '-O1', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                    '-I', RUNTIME/'runtime/include', '-I', runtime_core()/'runtime/include', '-I', ROOT/'native', '-I', ROOT/'tests/runtime',
                    ROOT/'tests/runtime/native_plan_owners.cpp', runtime_core()/'runtime/src/dispatch.cpp',
                    *sorted(generated.glob('*.cpp')), '-o', executable], check=True, timeout=90)
    subprocess.run([executable], check=True, timeout=10)


@pytest.mark.parametrize('row,reason', (
    ('range\t0001000C\t00010020\ttrap', 'splits a delay slot'),
    ('range\t00010060\t00010064\ttrap', 'splits a delay slot'),
    ('range\t00010040\t0001004C\tremove', 'source transfer enters removed'),
    ('replace\t00010000\t248EFFF9\tnative_plan_probe.hpp\tnative_probe::replace_case\tguest_return\tcpu', 'owned range'),
))
def test_native_range_rejects_ambiguous_source_control(toolchain, tmp_path, row, reason):
    _, translator = toolchain
    elf = tmp_path / 'range.elf'
    elf_fixture(elf)
    plan, output = tmp_path / 'range.tsv', tmp_path / 'generated'
    plan.write_text('at1-native-plan-v1\n' + row + '\n')
    result = subprocess.run([translator, elf, '--discover-indexed-jump-tables',
                             '--native-plan', plan, '--out', output],
                            capture_output=True, text=True, timeout=30)
    assert result.returncode == 1 and reason in result.stderr
    assert not output.exists()


@pytest.mark.parametrize('variant', ('inline', 'split', 'likely', 'scale-delay', 'other-load', 'hop'))
def test_emitted_switch_consumer(toolchain, tmp_path, variant):
    compiler, translator = toolchain
    elf = tmp_path / 'switch.elf'
    elf_fixture(elf, split=variant == 'split', variant=variant)
    site = {'split': SPLIT_JR, 'scale-delay': SCALE_DELAY_JR, 'hop': HOP_JR}.get(variant, JR)
    for name, options in [('old', []), ('bounded', ['--indexed-jump-table', f'{site:x}']),
                          ('auto-bounded', ['--discover-indexed-jump-tables', '--stats'])]:
        generated = tmp_path / name
        result = subprocess.run([translator, elf, '--out', generated, *options], check=True, timeout=60,
                                capture_output=True, text=True)
        if name == 'auto-bounded':
            assert f'indexed-table {site:08X} {FIRST:08X} {LAST:08X}' in result.stdout
        exe = tmp_path / f'consumer-{name}'
        subprocess.run([*compiler, '-std=c++20', '-O1', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                        '-I', RUNTIME/'runtime/include', '-I', runtime_core()/'runtime/include', '-I', ROOT/'native',
                        ROOT/'tests/runtime/recompiler_indexed_jump_table.cpp',
                        runtime_core()/'runtime/src/dispatch.cpp', *sorted(generated.glob('*.cpp')), '-o', exe], check=True, timeout=90)
        subprocess.run([exe, variant + '-' + name], check=True, timeout=10)


@pytest.mark.parametrize('fault', ('wrong_scale', 'index_clobber', 'negative_bound', 'unreached',
                                   'nonexec', 'outside_text', 'misaligned', 'truncated',
                                   'inline_guard_bypass', 'inline_interior_entry',
                                   'inline_pointer_entry', 'annulled_bound'))
def test_rejects_unproven_table(toolchain, tmp_path, fault):
    _, translator = toolchain
    elf = tmp_path / 'switch.elf'
    generated = tmp_path / 'generated'
    elf_fixture(elf, fault)
    result = subprocess.run([translator, elf, '--indexed-jump-table', f'{JR:x}', '--out', generated],
                            check=False, capture_output=True, text=True, timeout=10)
    assert result.returncode == 1, result.stdout + result.stderr
    assert 'unproven indexed jump table at 0x00010024' in result.stderr
    assert not generated.exists()  # in particular, do not emit a valid prefix of a malformed table

@pytest.mark.parametrize('fault', ('split_missing_bound', 'split_wrong_bound_reg', 'split_index_clobber',
                                   'split_fallthrough', 'split_second_predecessor', 'split_interior_entry',
                                   'split_delay_entry'))
def test_rejects_unproven_split_table(toolchain, tmp_path, fault):
    _, translator = toolchain
    elf = tmp_path / 'split.elf'
    generated = tmp_path / 'generated'
    elf_fixture(elf, fault, split=True)
    result = subprocess.run([translator, elf, '--indexed-jump-table', f'{SPLIT_JR:x}', '--out', generated],
                            check=False, capture_output=True, text=True, timeout=10)
    assert result.returncode == 1, result.stdout + result.stderr
    assert f'unproven indexed jump table at 0x{SPLIT_JR:08X}' in result.stderr
    assert not generated.exists()



@pytest.mark.parametrize('variant,fault', (
    ('inline', 'inline_guard_bypass'), ('inline', 'inline_pointer_entry'),
    ('inline', 'annulled_bound'), ('inline', 'index_clobber'),
    ('inline', 'truncated'), ('split', 'split_delay_entry'),
    ('split', 'split_second_predecessor'), ('scale-delay', 'scale_delay_likely'),
    ('hop', 'hop_signed_bound'), ('hop', 'hop_index_clobber'),
    ('hop', 'hop_fallback_reenters'), ('hop', 'hop_direct_entry'),
    ('hop', 'hop_pointer_entry')))
def test_automatic_discovery_does_not_promote_unproven_tables(toolchain, tmp_path, variant, fault):
    _, translator = toolchain
    elf = tmp_path / 'invalid.elf'
    elf_fixture(elf, fault, split=variant == 'split', variant=variant)
    result = subprocess.run([translator, elf, '--discover-indexed-jump-tables', '--stats'],
                            check=True, capture_output=True, text=True, timeout=20)
    assert 'indexed-table ' not in result.stdout


def test_discovery_reaches_nested_tables_to_a_fixed_point(toolchain, tmp_path):
    _, translator = toolchain
    elf = tmp_path / 'nested.elf'
    elf_fixture(elf, variant='nested')
    result = subprocess.run([translator, elf, '--discover-indexed-jump-tables', '--stats'],
                            check=True, capture_output=True, text=True, timeout=20)
    child = FIRST + 16 + 36
    assert f'indexed-table {JR:08X} {FIRST:08X} {LAST:08X}' in result.stdout
    assert f'indexed-table {child:08X} {BASE + 0x200:08X} {BASE + 0x240:08X}' in result.stdout
