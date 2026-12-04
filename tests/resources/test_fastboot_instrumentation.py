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
import subprocess
import sys
import pytest

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime/runtime'
SPEC = importlib.util.spec_from_file_location('instrument_fastboot_units', ROOT / 'tools/instrument_fastboot_units.py')
fast = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(fast)


@pytest.mark.parametrize('kind', ['directory', 'file', 'link', 'parent_link', 'inside', 'ancestor',
                                   'input_link', 'member_link', 'subdirectory', 'elf_link'])
def test_only_fresh_nonoverlapping_flat_nonsymlink_paths(raw_aot, tmp_path, kind):
    # The paths below are deliberately changed. Keep the shared retail tree read-only.
    source = tmp_path / 'inputs'
    source.mkdir()
    member = next(raw_aot.glob('unit_*.cpp'))
    shutil.copy2(member, source / member.name)
    elf = Path(os.environ['AT1_ELF'])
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
        source = raw_aot
        elf = tmp_path / 'alias.elf'
    with pytest.raises(ValueError, match='existing output|symlink|overlap|subdirectory'):
        fast.instrument(source, output, elf)
    assert (source / member.name).read_bytes() == member.read_bytes()
    if kind == 'file':
        assert output.read_bytes() == b'untouchable'


def test_rejected_input_preserves_files_and_failed_write_removes_partial_output(raw_aot, tmp_path, monkeypatch):
    elf = Path(os.environ['AT1_ELF'])
    binding = fast.snapshot(raw_aot, elf)
    output = tmp_path / 'fast'
    with pytest.raises(ValueError):
        fast.instrument(raw_aot, output, elf, {**binding, 'files': {}})
    assert not output.exists()

    real_open = Path.open
    def fail_receipt(path, *args, **kwargs):
        if path == output / fast.RECEIPT_NAME:
            raise OSError('cannot write receipt')
        return real_open(path, *args, **kwargs)
    with monkeypatch.context() as patch:
        patch.setattr(Path, 'open', fail_receipt)
        with pytest.raises(OSError, match='cannot write receipt'):
            fast.instrument(raw_aot, output, elf, binding)
    assert not output.exists()
    assert fast.snapshot(raw_aot, elf) == binding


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


def test_actual_retail_cli_and_production_hooks_with_real_module(tmp_path, monkeypatch, wide_stage):
    """Execute transformed source slices + production adapter, not hand-added hooks.

    Original cleanup body executes with bounded codec/free leaves; no playback/gameplay.
    """
    source = wide_stage
    elf = Path(os.environ['AT1_ELF'])
    binding = fast.snapshot(source, elf)
    output = tmp_path / 'actual-fast'
    script = ROOT / 'tools/instrument_fastboot_units.py'
    reviewed = tmp_path / 'actual-binding.json'
    checked([sys.executable, script, 'snapshot', '--input', source, '--elf', elf, '--binding', reviewed])
    checked([sys.executable, script, 'apply', '--input', source, '--elf', elf,
             '--binding', reviewed, '--output', output])
    result = json.loads((output / fast.RECEIPT_NAME).read_bytes())
    assert fast.snapshot(source, elf) == binding
    assert result['input'] == binding
    assert result['files'] == {name: fast.sha((output / name).read_bytes()) for name in binding['files']}
    with pytest.raises(ValueError):
        fast.instrument(source, output, elf, binding)
    assert json.loads((output / fast.RECEIPT_NAME).read_bytes()) == result
    text = (output / fast.OWNER).read_text()
    original_text = (source / fast.OWNER).read_text()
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
    scenario = (output / 'unit_0081.cpp').read_text()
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
    original = original_text[original_text.index('L_0014CED8:'):original_text.index('L_0014CF30:')]
    slices += 'void plain_poll(Cpu &c,std::uint32_t depth){\n' + original + 'L_0014CE28:throw std::runtime_error("decoder edge");}\n'
    slices += 'void plain_cleanup_return(Cpu &c,std::uint32_t depth){\n' + original_text[original_text.index('L_0014D054:'):original_text.index('L_0014D070:')] + '}\n'
    private_slices = tmp_path / 'private-slices.cpp'
    private_slices.write_text(slices)
    cxx = os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
    assert cxx, 'requires existing C++20 compiler'
    flags = [cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Wno-unused-label', '-Wno-unused-parameter',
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
    for mode in ('automatic', 'passive'):
        checked([binary, elf, mode], timeout=30)
