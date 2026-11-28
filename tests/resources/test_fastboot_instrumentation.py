"""Strict fresh-output fastboot instrumentation; no guest/game/window is launched.

Run with agent-storage and pytest --basetemp="$AGENT_OUT_DIR/pytest". Private
retail-generated slices stay in that disposable tree, never in public fixtures.
"""
from __future__ import annotations
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import pytest

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime/runtime'
SPEC = importlib.util.spec_from_file_location('instrument_fastboot_units', ROOT / 'tools/instrument_fastboot_units.py')
fast = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(fast)
PRIVATE = Path(os.environ.get('AT1_PRIVATE_ROOT', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))
TEXT_OBSERVER = re.compile(rb'if \(ps2::at1_text::observe\(c, 0x[0-9A-F]+u\)\) return;')


def contents(folder):
    return {p.name: p.read_bytes() for p in folder.iterdir()}


@pytest.fixture
def bound(tmp_path, monkeypatch):
    source = tmp_path / 'raw'
    source.mkdir()
    (source / 'units.hpp').write_bytes(b'#pragma once\n')
    text = '#include "units.hpp"\n'
    for pc, first in fast.LABEL_FIRST.items():
        text += f'L_{pc:08X}:\n' + first
    text += 'L_0014CED8:\n' + fast.ANDI + fast.BRANCH + 'L_0014CF1C:\n'
    (source / fast.OWNER).write_text(text)
    (source / 'unit_0074.cpp').write_text('#include "units.hpp"\nL_002D37D4:\n')
    (source / 'unit_0081.cpp').write_text('#include "units.hpp"\n// scenario movie owner\n')
    (source / 'data.bin').write_bytes(b'\0\xff\x80unmodified data')
    (source / 'producer.json').write_bytes(b'{"historical":"unchanged metadata"}\n')
    (source / 'unit_0028.cpp').write_bytes(b'#include "at1_widescreen.hpp"\n// existing widescreen body\n')
    (source / 'unit_000C.cpp').write_bytes(b'#include "at1_text_overlay.hpp"\n' + b'    if (ps2::at1_text::observe(c, 0x001321D4u)) return;\n' * 7)
    # Deliberately synthetic gates: substitute ONLY fixture identities, keeping
    # production exact statements, codeword, ELF mapping and path rules active.
    monkeypatch.setattr(fast, 'UNIT_SHA256', {n: fast.sha((source / n).read_bytes()) for n in fast.UNIT_SHA256})
    data = bytearray(fast.ELF_SIZE)
    struct.pack_into('<I', data, 28, 52)
    struct.pack_into('<8I', data, 52, 1, 0x1000, 0x100000, 0x100000, 9938616, 12745834, 7, 4096)
    for pc, word in fast.WORDS.items():
        struct.pack_into('<I', data, pc - 0xff000, word)
    start = fast.OPENING_ADDRESS - 0xff000
    data[start:start + len(fast.OPENING)] = fast.OPENING
    elf = tmp_path / 'game.elf'
    elf.write_bytes(data)
    monkeypatch.setattr(fast, 'ELF_SHA256', fast.sha(data))
    return source, elf, fast.snapshot(source, elf)


def test_four_exact_insertions_and_every_original_byte_preserved(bound, tmp_path):
    source, elf, binding = bound
    before = contents(source)
    output = tmp_path / 'fast'
    receipt = fast.instrument(source, output, elf, binding)
    assert contents(source) == before
    assert receipt['input'] == binding
    assert set(receipt['hooks']) == {'0014C8BC', '0014CFE4', '0014CF00', '0014D05C'}
    assert receipt['instrumenter_sha256'] == fast.sha((ROOT / 'tools/instrument_fastboot_units.py').read_bytes())
    assert receipt['adapter_sources'] == {n: fast.sha((ROOT / n).read_bytes()) for n in
                                        ('native/at1_fastboot.hpp', 'native/at1_fastboot.cpp')}
    assert json.loads((output / fast.RECEIPT_NAME).read_bytes()) == receipt
    assert receipt['files'] == {n: fast.sha((output / n).read_bytes()) for n in before}
    assert set(contents(output)) == set(before) | {fast.RECEIPT_NAME}
    changed = {n for n in before if before[n] != (output / n).read_bytes()}
    assert changed == {fast.OWNER}
    text = (output / fast.OWNER).read_text()
    for pc, first in fast.LABEL_FIRST.items():
        assert f'L_{pc:08X}:\n' + fast.call(pc) + first in text
    assert fast.ANDI + fast.call(0x14cf00) + fast.BRANCH in text
    assert 'L_0014CF00:' not in text
    assert text.count('session().before_instruction') == 4
    restored = text.removeprefix(fast.INCLUDE)
    for pc in [*fast.LABEL_FIRST, 0x14cf00]:
        restored = restored.replace(fast.call(pc), '')
    assert restored.encode() == before[fast.OWNER]
    assert sum(b.count(b'if (ps2::at1_text::observe') for b in contents(output).values()) == 7
    # Convenience API has the same strict gates without requiring a snapshot.
    assert fast.instrument(source, tmp_path / 'automatic', elf)['input'] == binding


@pytest.mark.parametrize('drift', ['metadata', 'header', 'extra', 'missing', 'binding'])
def test_reviewed_binding_covers_all_input_and_inventory_bytes(bound, tmp_path, drift):
    source, elf, binding = bound
    if drift == 'missing':
        (source / 'producer.json').unlink()
    elif drift == 'binding':
        binding = {**binding, 'unknown': True}
    else:
        name = {'metadata': 'producer.json', 'header': 'units.hpp', 'extra': 'new.txt'}[drift]
        (source / name).write_bytes(b'drift')
    before = contents(source)
    with pytest.raises(ValueError, match='hash binding drift'):
        fast.instrument(source, tmp_path / 'fast', elf, binding)
    assert not (tmp_path / 'fast').exists() and contents(source) == before


@pytest.mark.parametrize('drift', ['missing', 'duplicate', 'owner', 'first', 'andi', 'branch', 'slot',
                                   'budget', 'inline_label', 'boundary', 'unrelated_unit_byte', 'title_byte', 'scenario_byte'])
def test_new_snapshot_cannot_bless_unknown_units_or_changed_seams(bound, tmp_path, drift):
    source, elf, _ = bound
    path = source / fast.OWNER
    text = path.read_text()
    if drift == 'owner':
        path.rename(source / 'unit_0014.cpp')
    elif drift == 'missing':
        text = text.replace('L_0014C8BC:', 'L_0014C8B8:')
    elif drift == 'duplicate':
        (source / 'other.cpp').write_text('L_0014C8BC:\n')
    elif drift == 'first':
        text = text.replace('- 16u', '- 32u')
    elif drift == 'andi':
        text = text.replace('& 8ull', '& 16ull')
    elif drift == 'branch':
        text = text.replace('== 0ull', '!= 0ull')
    elif drift == 'slot':
        text = text.replace('ld64((c.r[29].w[0]))', 'ld64((c.r[29].w[0] + 8u))')
    elif drift == 'budget':
        text = text.replace('budget -= 5', 'budget -= 4')
    elif drift == 'inline_label':
        text = text.replace(fast.ANDI, fast.ANDI + 'L_0014CF00:\n')
    elif drift == 'boundary':
        text = text.replace(fast.ANDI, 'L_0014CEF0:\n' + fast.ANDI)
    elif drift == 'title_byte':
        p = source / 'unit_0074.cpp'
        p.write_bytes(p.read_bytes() + b'// drift\n')
    elif drift == 'scenario_byte':
        p = source / 'unit_0081.cpp'
        p.write_bytes(p.read_bytes() + b'// drift\n')
    else:
        text += '// unrelated byte also forbidden by pinned whole-unit hash\n'
    if drift != 'owner':
        path.write_text(text)
    with pytest.raises(ValueError):
        fast.snapshot(source, elf)
    assert not (tmp_path / 'fast').exists()


@pytest.mark.parametrize('kind', ['hash', 'size', 'mapping', 'word', 'filename'])
def test_actual_full_elf_mapping_words_and_nul_filename_required(bound, tmp_path, monkeypatch, kind):
    source, elf, _ = bound
    data = bytearray(elf.read_bytes())
    where = {'hash': -1, 'mapping': 56, 'word': 0x14cf00 - 0xff000,
             'filename': fast.OPENING_ADDRESS - 0xff000 + len(fast.OPENING) - 1}
    if kind == 'size':
        data.pop()
    else:
        data[where[kind]] ^= 1
    wrong = tmp_path / 'wrong.elf'
    wrong.write_bytes(data)
    if kind not in ['hash', 'size']:
        monkeypatch.setattr(fast, 'ELF_SHA256', fast.sha(data))
    with pytest.raises(ValueError, match={'hash': 'SHA-256', 'size': 'SHA-256', 'mapping': 'mapping drift',
                                         'word': 'instruction drift', 'filename': 'filename witness'}[kind]):
        fast.instrument(source, tmp_path / 'fast', wrong)
    assert not (tmp_path / 'fast').exists()


@pytest.mark.parametrize('kind', ['directory', 'file', 'link', 'parent_link', 'inside', 'ancestor',
                                   'input_link', 'member_link', 'subdirectory', 'elf_link'])
def test_only_fresh_nonoverlapping_flat_nonsymlink_paths(bound, tmp_path, kind):
    source, elf, binding = bound
    output = tmp_path / 'fast'
    if kind == 'directory':
        output.mkdir()
    elif kind == 'file':
        output.write_bytes(b'untouchable')
    elif kind == 'link':
        output.symlink_to(tmp_path / 'missing')
    elif kind == 'parent_link':
        (tmp_path / 'alias').symlink_to(tmp_path, target_is_directory=True)
        output = tmp_path / 'alias/fast'
    elif kind == 'inside':
        output = source / 'fast'
    elif kind == 'ancestor':
        output = tmp_path
    elif kind == 'input_link':
        (tmp_path / 'alias').symlink_to(source, target_is_directory=True)
        source = tmp_path / 'alias'
    elif kind == 'member_link':
        (source / 'evil').symlink_to(elf)
    elif kind == 'subdirectory':
        (source / 'nested').mkdir()
    else:
        (tmp_path / 'alias.elf').symlink_to(elf)
        elf = tmp_path / 'alias.elf'
    with pytest.raises(ValueError, match='existing output|symlink|overlap|subdirectory'):
        fast.instrument(source, output, elf, binding)
    assert fast.INCLUDE.encode() not in (source / fast.OWNER).read_bytes()
    if kind == 'file':
        assert output.read_bytes() == b'untouchable'


def test_reinstrumentation_write_failure_and_source_race_fail_closed(bound, tmp_path, monkeypatch):
    source, elf, binding = bound
    output = tmp_path / 'fast'
    fast.instrument(source, output, elf)
    with pytest.raises(ValueError, match='already fastboot'):
        fast.snapshot(output, elf)
    real_open = Path.open
    def failing(path, *args, **kwargs):
        if path.parent == tmp_path / 'partial' and path.name == fast.OWNER:
            raise OSError('injected write failure')
        return real_open(path, *args, **kwargs)
    with monkeypatch.context() as m:
        m.setattr(Path, 'open', failing)
        with pytest.raises(OSError, match='injected write'):
            fast.instrument(source, tmp_path / 'partial', elf, binding)
    assert not (tmp_path / 'partial').exists() and output.is_dir()
    real_read = fast.read_inputs
    count = 0
    def race(folder):
        nonlocal count
        count += 1
        result = real_read(folder)
        if count == 2:
            result['data.bin'] = b'concurrent drift'
        return result
    monkeypatch.setattr(fast, 'read_inputs', race)
    with pytest.raises(ValueError, match='changed during bound copy'):
        fast.instrument(source, tmp_path / 'race', elf)
    assert not (tmp_path / 'race').exists()


def test_cli_snapshot_apply_and_binding_write_boundary(bound, tmp_path, monkeypatch):
    source, elf, _ = bound
    binding = tmp_path / 'binding.json'
    base = ['fastboot', 'snapshot', '--input', str(source), '--elf', str(elf), '--binding', str(binding)]
    monkeypatch.setattr(sys, 'argv', base)
    fast.main()
    with pytest.raises(FileExistsError):
        fast.main()
    monkeypatch.setattr(sys, 'argv', [base[0], 'apply', *base[2:], '--output', str(tmp_path / 'cli')])
    fast.main()
    assert (tmp_path / 'cli' / fast.RECEIPT_NAME).is_file()
    monkeypatch.setattr(sys, 'argv', [*base[:-1], str(source / 'bad.json')])
    with pytest.raises(SystemExit):
        fast.main()
    assert not (source / 'bad.json').exists()


@pytest.mark.parametrize('value', ['{"a":1,"a":2}', '{"a":NaN}', '{} {}'])
def test_binding_rejects_ambiguous_json(tmp_path, value):
    path = tmp_path / 'bad.json'
    path.write_text(value)
    with pytest.raises(ValueError):
        fast.load_binding(path)


def checked(args, timeout=120):
    result = subprocess.run(list(map(str, args)), capture_output=True, text=True, timeout=timeout)
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout


def test_actual_text_fastboot_widescreen_composition_preserves_all_prior_bytes(tmp_path):
    source = PRIVATE / 'generated/retail-2f0a3fe2-text-ascii'
    elf = PRIVATE / 'retail-files/SLPS_256.04'
    if not source.is_dir() or not elf.is_file():
        pytest.skip('requires private retail ELF/AOT; no game data downloads')
    wide_spec = importlib.util.spec_from_file_location('composition_widescreen', ROOT / 'tools/instrument_widescreen_units.py')
    wide = importlib.util.module_from_spec(wide_spec)
    wide_spec.loader.exec_module(wide)
    fast_output = tmp_path / 'text-fast'
    receipt = fast.instrument(source, fast_output, elf)
    output = tmp_path / 'text-fast-wide'
    wide.instrument(fast_output, output, elf, wide.snapshot(fast_output, elf))
    wide_units = {*wide.COMPOSITION_UNITS, *wide.VISIBILITY_UNITS, wide.SCENE_CLIP_OWNER, 'unit_0028.cpp', 'unit_0090.cpp'}
    for name in receipt['files']:
        before = (fast_output / name).read_bytes()
        after = (output / name).read_bytes()
        if name in wide.Q38_STEPS:
            # The Q38 observer adds a header and individual read-only calls.
            # Strip only those insertions and compare every original byte.
            restored = after.removeprefix(wide.INCLUDE.encode())
            assert restored != after, name
            for _, step in wide.Q38_STEPS[name]:
                call = f'    {wide.SESSION}.observe_q38(c, ps2::at1_widescreen::Patch::Q38Step::{step});\n'.encode()
                assert restored.count(call) == 1, (name, step)
                restored = restored.replace(call, b'', 1)
            assert restored == before, name
        elif name == wide.BATTLE_BURST_OWNER:
            # Only the Burst include and four label-bound invocation calls may differ.
            prefix = wide.BATTLE_HUD_INCLUDE.encode()
            assert after.startswith(prefix) and not before.startswith(prefix), name
            restored = after.removeprefix(prefix)
            for pc, method in wide.BATTLE_BURST_SITES:
                label = f'L_{pc:08X}:\n'.encode()
                inserted = label + f'    ps2::at1_battle_hud::{method}(c);\n'.encode()
                assert restored.count(inserted) == 1, (name, method)
                restored = restored.replace(inserted, label, 1)
            assert restored == before, name
        elif name not in wide_units:
            assert before == after, name
        assert TEXT_OBSERVER.findall(before) == TEXT_OBSERVER.findall(after), name
    assert (output / 'unit_0090.cpp').read_bytes().count(wide.CALL_3D.encode()) == 1
    assert (output / 'unit_0028.cpp').read_bytes().count(wide.CALL_2D.encode()) == 1
    assert sum((output / n).read_bytes().count(b'session().before_instruction') for n in receipt['files']) == 4
    body = (output / fast.OWNER).read_text()
    for pc in (0x14c8bc, 0x14cfe4, 0x14cf00, 0x14d05c):
        assert body.count(fast.call(pc)) == 1
    assert 'session().movie_packet();' in body
    assert receipt['input'] == fast.snapshot(source, elf)


def test_actual_retail_cli_and_production_hooks_with_real_module(tmp_path, monkeypatch):
    """Execute transformed source slices + production adapter, not hand-added hooks.

    Original cleanup body executes with bounded codec/free leaves; no playback/gameplay.
    """
    source = PRIVATE / 'generated/retail-2f0a3fe2-text-ascii'
    elf = PRIVATE / 'retail-files/SLPS_256.04'
    if not source.is_dir() or not elf.is_file():
        pytest.skip('requires private retail ELF/AOT; no game data downloads')
    binding = fast.snapshot(source, elf)
    output = tmp_path / 'actual-fast'
    # Exercise real executable CLI with UNMODIFIED production hash constants.
    script = ROOT / 'tools/instrument_fastboot_units.py'
    reviewed = tmp_path / 'actual-binding.json'
    checked([sys.executable, script, 'snapshot', '--input', source, '--elf', elf, '--binding', reviewed])
    result = json.loads(checked([sys.executable, script, 'apply', '--input', source, '--elf', elf,
                                '--binding', reviewed, '--output', output]))
    assert len(result['hooks']) == 4
    assert fast.snapshot(source, elf) == binding
    for name in binding['files']:
        if name != fast.OWNER:
            assert (source / name).read_bytes() == (output / name).read_bytes()
    assert TEXT_OBSERVER.findall((source / fast.OWNER).read_bytes()) == TEXT_OBSERVER.findall(
        (output / fast.OWNER).read_bytes())
    text = (output / fast.OWNER).read_text()
    def part(lo, hi):
        return text[text.index(f'L_{lo:08X}:'):text.index(f'L_{hi:08X}:')]
    # Keep entire original selected blocks; only external callees become stubs.
    bodies = {'native_title': part(0x14c8bc, 0x14c8d0),
              'native_loop_entry': part(0x14cfe4, 0x14d01c),
              'native_poll': part(0x14ced8, 0x14cf30),
              'native_scenario_poll': part(0x14ce04, 0x14cf30),
              'native_cleanup_return': part(0x14d054, 0x14d070),
              'native_poll_result': part(0x14d034, 0x14d070),
              'native_decoder_cleanup': part(0x14cf30, 0x14cfe4),
              'native_decoder_video_mode': part(0x14cb88, 0x14cbc0),
              'native_decoder_mode': part(0x14cbc0, 0x14cbc8)}
    scenario = (output / 'unit_0081.cpp').read_bytes()
    assert fast.sha(scenario) == fast.UNIT_SHA256['unit_0081.cpp']
    scenario = scenario.decode()
    def scenario_part(lo, hi):
        return scenario[scenario.index(f'L_{lo:08X}:'):scenario.index(f'L_{hi:08X}:')]
    bodies.update(native_scenario_movie_tick=scenario_part(0x305c40, 0x305c6c),
                  native_scenario_movie_update=scenario_part(0x305c6c, 0x305cd4),
                  native_scenario_movie_cleanup=scenario_part(0x305cd4, 0x305d34))
    # Follow the production title transform after the fastboot stage. Fastboot
    # itself pins but does not edit this title unit.
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    menu_spec = importlib.util.spec_from_file_location('at1_menu_keyboard', ROOT / 'tools/instrument_menu_keyboard_units.py')
    assert menu_spec is not None and menu_spec.loader is not None
    menu = importlib.util.module_from_spec(menu_spec)
    menu_spec.loader.exec_module(menu)
    title = menu.transform_unit('unit_0074.cpp', (output / 'unit_0074.cpp').read_text())
    def title_part(lo, hi):
        return title[title.index(f'L_{lo:08X}:'):title.index(f'L_{hi:08X}:')]
    bodies['native_title_wait'] = title_part(0x2d3868, 0x2d3940)
    # Stop at the original caller's return boundary; never fall into another slice.
    bodies['native_title_movie_call'] = title_part(0x2d37d4, 0x2d37dc) + 'return;\n'
    slices = '#include "at1_fastboot.hpp"\n#include "ps2/generated.hpp"\n#include <stdexcept>\nusing namespace ps2;\n'
    slices += ''.join(f'void unit_{name}(Cpu&,std::uint32_t,std::uint32_t);\n'
                      for name in ('0000', '0001', '0003', '0004', '0010', '0011', '0013', '0073',
                                   '0081', '0083', '008F', '0098', '0099', '009A', '00A8'))
    for name, body in bodies.items():
        missing = set(re.findall(r'goto (L_[0-9A-F]+);', body)) - set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        traps = ''.join(label + ': throw std::runtime_error("unselected decoder edge");\n' for label in sorted(missing))
        slices += f'void {name}(Cpu &c,std::uint32_t depth){{\n{body}{traps}}}\n'
    # Original/no-hook controls are derived from the same private bytes.
    original = bodies['native_poll']
    original = original.replace(fast.call(0x14cf00), '')
    slices += 'void plain_poll(Cpu &c,std::uint32_t depth){\n' + original + 'L_0014CE28:throw std::runtime_error("decoder edge");}\n'
    slices += 'void plain_cleanup_return(Cpu &c,std::uint32_t depth){\n' + bodies['native_cleanup_return'].replace(fast.call(0x14d05c), '') + '}\n'
    private_slices = tmp_path / 'private-slices.cpp'
    private_slices.write_text(slices)
    cxx = os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
    assert cxx, 'requires existing C++20 compiler'
    flags = [cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-unused-parameter',
             '-ffunction-sections', '-fdata-sections', '-I' + str(ROOT / 'native'), '-I' + str(RUNTIME / 'include')]
    # The complete transformed AOT units must also compile against real headers.
    checked([*flags, '-fsyntax-only', output / fast.OWNER])
    title_unit = tmp_path / 'unit_0074.cpp'
    title_unit.write_text(title)
    checked([*flags, '-I' + str(output), '-fsyntax-only', title_unit])
    binary = tmp_path / 'native-fastboot'
    checked([*flags, *(ROOT / 'native' / (name + '.cpp') for name in
                      ('at1_fastboot', 'at1_text_overlay', 'at1_font_raster', 'at1_ui_text', 'at1_story_controls')),
             ROOT / 'tests/resources/native_fastboot_test.cpp', private_slices, '-Wl,--gc-sections', '-o', binary])
    results = {mode: checked([binary, elf, mode], timeout=30).strip() for mode in ('automatic', 'passive')}
    assert all('PASS' in result for result in results.values())
    (tmp_path.parent / 'fastboot-native-results.json').write_text(json.dumps(results, indent=2) + '\n')
