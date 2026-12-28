"""Each decoded text instruction binds its owners directly in the native plan."""
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import native_plan  # noqa: E402

CORE, UI = 'ps2::at1_text::', 'ps2::at1_ui_text::'
EXPECTED = {
    0x195d74: [CORE + 'parser_entry'],
    0x196014: [CORE + 'parser_complete'],
    0x1321d4: [UI + 'metric', CORE + 'metric_advance'],
    0x132cd8: [UI + 'metric', CORE + 'metric_advance'],
    0x13f2e8: [CORE + 'retire_dialogue_slot', UI + 'copied_dialogue', CORE + 'publish_dialogue'],
    0x13f444: [CORE + 'select_dialogue'],
    0x131440: [CORE + 'glyph_leaf'],
    0x18bdd0: [CORE + 'translate_choices'],
    0x1401e0: [CORE + 'fit_dialogue_balloon'],
}


@pytest.fixture
def rows(monkeypatch):
    # The decoded retail words are proven by the ELF binding; this checks only
    # which owners the plan names at those instructions and in which order.
    monkeypatch.setattr(native_plan, 'retail_elf_binding', lambda image, words: {'words': words})
    encoded, _, _ = native_plan.plan_for(('text',), b'', stages=('text',))
    lines = encoded.decode().splitlines()
    assert lines[0] == 'at1-native-plan-v1'
    return [line.split('\t') for line in lines[1:]]


def test_text_instructions_name_their_owners_without_shared_dispatch(rows):
    events = {}
    for row in rows:
        events.setdefault(int(row[1], 16), []).append(row)
    for pc, callees in EXPECTED.items():
        chain = events[pc]
        assert [row[4] for row in chain] == callees, f'{pc:08X}'
        word = f'{native_plan.TEXT_WORDS[pc]:08X}'
        for row in chain:
            # Every owner keeps the decoder's cycle flush and returns only after
            # completing the source instruction; metrics receive their own PC.
            assert row[0] == 'before' and row[2] == word and row[5] == 'return_true'
            assert row[6:] == (['cpu', 'pc'] if row[4].endswith('metric') or
                               row[4].endswith('metric_advance') else ['cpu'])
    assert not any(row[4].endswith('::observe') for row in rows)


def test_planned_text_owners_compile_as_emitted(rows, tmp_path):
    compiler = shutil.which('clang++') or shutil.which('g++')
    if not compiler:
        pytest.skip('C++ compiler unavailable')
    headers = sorted({row[3] for row in rows})
    body = []
    for row in rows:
        pc = int(row[1], 16)
        arguments = ', '.join('c' if value == 'cpu' else f'0x{pc:08X}u' for value in row[6:])
        call = f'{row[4]}({arguments})'
        body.append(f'    if ({call}) return;' if row[5] == 'return_true' else f'    {call};')
    source = tmp_path / 'text_plan_events.cpp'
    source.write_text(''.join(f'#include "{header}"\n' for header in headers) +
                      'void text_plan_events(ps2::Cpu &c) {\n' + '\n'.join(body) + '\n}\n')
    result = subprocess.run([compiler, '-std=c++20', '-fsyntax-only', '-w', '-I', ROOT / 'native',
                             '-I', ROOT / 'upstream/runtime/runtime/include', '-I', ROOT / 'upstream/runtime/core/runtime/include', source],
                            capture_output=True, text=True)
    assert result.returncode == 0, result.stderr


def test_native_plan_navigation_refuses_wrong_elf_without_writing(tmp_path):
    wrong = tmp_path / 'not-retail.elf'
    wrong.write_bytes(b'wrong input')
    refused = subprocess.run([sys.executable, ROOT / 'tools/native_plan.py', '--elf', wrong,
                              '--pc','13f2e8'],capture_output=True,text=True,cwd=tmp_path)
    assert refused.returncode == 2 and 'unsupported actual ELF' in refused.stderr
    assert sorted(p.name for p in tmp_path.iterdir()) == ['not-retail.elf']
