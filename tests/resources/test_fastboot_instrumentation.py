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
sys.path.insert(0, str(ROOT / 'tools'))
SPEC = importlib.util.spec_from_file_location('instrument_fastboot_units', ROOT / 'tools/instrument_fastboot_units.py')
fast = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(fast)
from native_compilation_fixture import compilation
from aot_stage import (Compilation, COMPILATION_RECEIPT, ELF_SHA256, file_hashes,
                       load_binding, plain_path, read_inputs)


@pytest.mark.parametrize('kind', ['directory', 'file', 'link', 'parent_link', 'inside', 'ancestor',
                                   'input_link', 'member_link', 'subdirectory', 'elf_link'])
def test_only_fresh_nonoverlapping_flat_nonsymlink_paths(tmp_path, kind):
    source = tmp_path / 'inputs'
    source.mkdir()
    (source / 'units.hpp').touch()
    member = source / 'unit_0000.cpp'
    member.write_text('original contents')
    elf = tmp_path / 'game.elf'
    elf.touch()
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
        files = read_inputs(source)
        plain_path(elf)
        # Invented bytes exercise filesystem publication, not retail qualification.
        product = Compilation(files, {'format': 'at1-raw-ee-translation-v1',
            'inputs': {'elf': ELF_SHA256, 'fixture': True}, 'files': file_hashes(files)},
            {'tools/instrument_text_units.py': 'a' * 64}, origin=source.resolve())
        product.stages['text'] = {}
        product.write(output)
    assert member.read_text() == 'original contents'
    if kind == 'file':
        assert output.read_bytes() == b'untouchable'


def test_rejected_input_preserves_files_and_failed_write_removes_partial_output(raw_aot, tmp_path, monkeypatch):
    elf = Path(os.environ['AT1_ELF'])
    product = compilation('fastboot', raw=raw_aot, elf=elf)
    before = file_hashes(read_inputs(raw_aot))
    output = tmp_path / 'fast'
    real_open = Path.open
    def fail_receipt(path, *args, **kwargs):
        if path == output / COMPILATION_RECEIPT:
            raise OSError('cannot write receipt')
        return real_open(path, *args, **kwargs)
    with monkeypatch.context() as patch:
        patch.setattr(Path, 'open', fail_receipt)
        with pytest.raises(OSError, match='cannot write receipt'):
            product.write(output)
    assert not output.exists()
    assert file_hashes(read_inputs(raw_aot)) == before


@pytest.mark.parametrize('value', ['{"a":1,"a":2}', '{"a":NaN}', '{} {}'])
def test_binding_rejects_ambiguous_json(tmp_path, value):
    path = tmp_path / 'bad.json'
    path.write_text(value)
    with pytest.raises(ValueError):
        load_binding(path)


def checked(args, timeout=120):
    result = subprocess.run(list(map(str, args)), capture_output=True, text=True, timeout=timeout)
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout


def test_actual_retail_cli_and_production_hooks_with_real_module(tmp_path, monkeypatch, raw_aot):
    """Execute transformed source slices + production adapter, not hand-added hooks.

    Original cleanup body executes with bounded codec/free leaves; no playback/gameplay.
    """
    source = raw_aot
    elf = Path(os.environ['AT1_ELF'])
    before = file_hashes(read_inputs(source))
    output = tmp_path / 'actual-fast'
    script = ROOT / 'tools/native_compilation.py'
    checked([sys.executable, script, '--input', source, '--elf', elf,
             '--through', 'fastboot', '--output', output])
    result = json.loads((output / COMPILATION_RECEIPT).read_bytes())
    assert file_hashes(read_inputs(source)) == before
    assert list(result['stages']) == ['text', 'fastboot']
    assert result['output'] == file_hashes({name: data for name, data in read_inputs(output).items()
                                          if name != COMPILATION_RECEIPT})
    with pytest.raises(ValueError, match='existing output'):
        compilation('fastboot', raw=source, elf=elf).write(output)
    assert json.loads((output / COMPILATION_RECEIPT).read_bytes()) == result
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
