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
                             '-I', ROOT / 'upstream/runtime/runtime/include', source],
                            capture_output=True, text=True)
    assert result.returncode == 0, result.stderr

def test_native_plan_navigation_reads_real_owner_chain_and_containing_range(tmp_path):
    elf = ROOT / 'game-data/boot.elf'
    if not elf.is_file():
        pytest.skip('pinned retail ELF needed')
    command = [sys.executable, ROOT / 'tools/native_plan.py', '--elf', elf]
    def query(pc, *extra):
        result = subprocess.run([*command,'--pc',pc,*extra], check=True,
                                capture_output=True,text=True,cwd=tmp_path)
        return [line.split('\t') for line in result.stdout.splitlines()]
    from aot_stage import NATIVE_STAGES, require_retail_elf
    image = require_retail_elf(elf.read_bytes())

    def emitted(through):
        stages = NATIVE_STAGES[:NATIVE_STAGES.index(through) + 1]
        encoded, _, _ = native_plan.plan_for(stages, image, stages=stages)
        return [line.split('\t') for line in encoded.decode().splitlines()[1:]]

    text_rows = emitted('text')
    chains = {}
    for row in text_rows:
        chains.setdefault(row[1], []).append(row)
    chain_pc, chain = next((pc, chain) for pc, chain in chains.items() if len(chain) > 1)
    assert query(chain_pc, '--through', 'text') == chain

    resource_rows = emitted('resource')
    entries = {row[1] for row in resource_rows if row[0] == 'replace'}
    region = next(row for row in resource_rows if row[0] == 'range' and
                  row[1] in entries and int(row[2], 16) - int(row[1], 16) > 4)
    interior_pc = f'{int(region[1], 16) + 4:08X}'
    interior = query(interior_pc, '--through', 'resource')
    assert region in interior
    entry_rows = [row for row in resource_rows if row[0] != 'range' and row[1] == region[1]]
    assert [row for row in interior if row[0] != 'range' and row[1] == region[1]] == entry_rows
    assert interior == sorted(interior, key=resource_rows.index)

    full_rows = emitted(NATIVE_STAGES[-1])
    owner = next(row for row in full_rows if row[0] == 'owner' and
                 int(row[-1].removeprefix('end:'), 16) - int(row[1], 16) > 4)
    owner_rows = query(f'{int(owner[1],16) + 4:08X}')
    assert owner in owner_rows
    assert owner_rows == sorted(owner_rows, key=full_rows.index)

    missing_pc = next(f'{pc:08X}' for pc in range(0x100000, 0x100100, 4)
                      if f'{pc:08X}' not in chains)
    missing = subprocess.run([*command,'--pc',missing_pc,'--through','text'],
                             capture_output=True,text=True,cwd=tmp_path)
    assert missing.returncode == 1 and 'later source transforms are not queried' in missing.stderr
    wrong = tmp_path / 'not-retail.elf'
    wrong.write_bytes(b'wrong input')
    refused = subprocess.run([sys.executable, ROOT / 'tools/native_plan.py', '--elf', wrong,
                              '--pc',chain_pc],capture_output=True,text=True)
    assert refused.returncode == 2 and 'unsupported actual ELF' in refused.stderr
    assert sorted(p.name for p in tmp_path.iterdir()) == ['not-retail.elf']
