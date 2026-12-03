"""EE ELF discovery and the generated switch through the real static registry."""
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime'
BASE, TABLE = 0x10000, 0x1FFFC
JR, FIRST, LAST = BASE + 0x24, BASE + 0x60, BASE + 0x4010
SPLIT_JR = BASE + 0x38


def elf_fixture(path, fault=None, split=False):
    code = bytearray(0x4070)
    data = struct.pack('<4I', BASE + 0xA0, FIRST, LAST, BASE + 0xC0)
    if fault in ('nonexec', 'outside_text', 'misaligned'):
        second = LAST + 1 if fault == 'misaligned' else BASE + 0x4060
        data = struct.pack('<4I', BASE + 0xA0, FIRST, second, BASE + 0xC0)
    if fault == 'truncated':
        data = data[:8]  # second slot exists only in zero-fill, not in the ELF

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
    for target, value in [(FIRST, 0x11), (LAST, 0x22), (BASE + 0xA0, 0x33), (BASE + 0xC0, 0x44)]:
        # The linear weak-candidate walk rejects this valid case: it explores
        # the impossible fall-through of an unconditional beq into an invalid word.
        emit(target, 0x10000003, 0x24A50001, 0x74000000, 0,
             0x24020000 | value, 0x03E00008, 0)
    emit(BASE + 0x4060, 0x24020077, 0x03E00008, 0)

    note = b'\0.text\0.shstrtab\0'
    raw = bytearray(0x5000)
    raw[:16] = b'\x7fELF\x01\x01\x01'.ljust(16, b'\0')
    nonexec = fault == 'nonexec'
    struct.pack_into('<HHIIIIIHHHHHH', raw, 16, 2, 8, 1, BASE, 52, 0x4300, 0, 52, 32, 3 if nonexec else 2, 40, 3, 2)
    exec_size = 0x4060 if nonexec else len(code)
    struct.pack_into('<8I', raw, 52, 1, 0x100, BASE, BASE, exec_size, exec_size, 5, 4)
    struct.pack_into('<8I', raw, 84, 1, 0x4200, TABLE - 4, TABLE - 4, len(data), 16, 4, 4)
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
    src = RUNTIME / 'recomp'
    subprocess.run([*compiler, '-std=c++20', '-O1', '-I', RUNTIME/'runtime/include',
                    *(src/f'{name}.cpp' for name in ('main', 'r5900', 'elf', 'analysis', 'codegen', 'eerecomp_gen', 'snr2')),
                    '-o', out], check=True, timeout=120)
    return compiler, out


@pytest.mark.parametrize('split', (False, True), ids=('inline', 'split-delay-bound'))
def test_emitted_switch_consumer(toolchain, tmp_path, split):
    compiler, translator = toolchain
    elf = tmp_path / 'switch.elf'
    elf_fixture(elf, split=split)
    site = SPLIT_JR if split else JR
    for name, options in [('old', []), ('bounded', ['--indexed-jump-table', f'{site:x}'])]:
        generated = tmp_path / name
        subprocess.run([translator, elf, '--out', generated, *options], check=True, timeout=60)
        exe = tmp_path / f'consumer-{name}'
        subprocess.run([*compiler, '-std=c++20', '-O1', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                        '-I', RUNTIME/'runtime/include', '-I', ROOT/'native',
                        ROOT/'tests/runtime/recompiler_indexed_jump_table.cpp',
                        RUNTIME/'runtime/src/dispatch.cpp', *sorted(generated.glob('*.cpp')), '-o', exe], check=True, timeout=90)
        subprocess.run([exe, ('split-' if split else '') + name], check=True, timeout=10)


@pytest.mark.parametrize('fault', ('wrong_scale', 'index_clobber', 'negative_bound', 'unreached',
                                   'nonexec', 'outside_text', 'misaligned', 'truncated'))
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
                                   'split_fallthrough', 'split_second_predecessor', 'split_interior_entry'))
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
