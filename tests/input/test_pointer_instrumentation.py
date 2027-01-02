"""Exact choice-only AOT hooks, input binding and fresh output validation."""
from __future__ import annotations
import os
from pathlib import Path
import shutil
import subprocess
import sys
import pytest
from retail_test_inputs import private_path

ROOT = Path(__file__).resolve().parents[2]
ELF = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
GENERATED = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_GENERATED')


from native_compilation_fixture import compilation, compile_until, compile_sources
from aot_stage import load_binding, replace_once, source_block


@pytest.fixture
def actual():
    if ELF is None or GENERATED is None or not ELF.is_file() or not GENERATED.is_dir():
        pytest.skip('private exact-retail ELF/AOT unavailable')
    return GENERATED


@pytest.mark.parametrize('drift', ['elf', 'unit', 'duplicate', 'missing', 'first', 'operand', 'binding', 'reinstrument'])
def test_refuses_drift_before_creating_output(actual, tmp_path, drift):
    source = tmp_path / 'source'
    shutil.copytree(actual, source)
    elf = ELF
    if drift == 'elf':
        elf = tmp_path / 'wrong.elf'
        elf.write_bytes(b'not retail')
    elif drift == 'binding':
        (source / 'units.hpp').write_bytes((source / 'units.hpp').read_bytes() + b'// unbound\n')
    elif drift == 'reinstrument':
        first = tmp_path / 'first'
        compile_until(first, 'pointer', raw=source, elf=ELF)
        source = first
    else:
        path = source / 'unit_0007.cpp'
        original = path.read_text()
        selector = source_block(original, 0x11e830, 0x11efbc)
        text = {
            'unit': lambda t: t + '// arbitrary complete-body drift\n',
            'duplicate': lambda t: t + '\nL_0018BDD0:\n',
            'missing': lambda t: t.replace('L_0011E830:', 'L_0011E831:'),
            'first': lambda t: t.replace('c.r[29].w[0] - 16u', 'c.r[29].w[0] - 32u', 1),
            'operand': lambda t: replace_once(t, selector, replace_once(selector,
                'set32(c.r[15], ld32(0x00ADEA30u));\n'
                '    c.r[15].d[0] = c.r[15].d[0] & 8192ull;',
                'set32(c.r[15], ld32(0x00ADEA30u));\n'
                '    c.r[15].d[0] = c.r[15].d[0] & 16384ull;')),
        }[drift](original)
        assert text != original, f'{drift} did not mutate the translation'
        path.write_text(text, newline='\n')
    out = tmp_path / 'refused'
    with pytest.raises((ValueError, KeyError)):
        compile_sources(source, elf, through='pointer').write(out)
    assert not out.exists()


def test_compiler_paths_and_cli_are_fresh_and_strict(actual, tmp_path):
    out = tmp_path / 'out'
    out.mkdir()
    product = compilation('pointer', raw=actual, elf=ELF)
    with pytest.raises(ValueError, match='existing output'):
        product.write(out)
    link = tmp_path / 'linked'
    link.symlink_to(actual, target_is_directory=True)
    with pytest.raises(ValueError, match='symlink'):
        compile_sources(link, ELF, through='pointer')
    with pytest.raises(ValueError, match='overlap'):
        product.write(actual / 'nested-refused')
    command = [sys.executable, str(ROOT / 'tools/native_compilation.py'),
               '--input', str(actual), '--elf', str(ELF), '--through', 'pointer',
               '--translator', os.environ['AT1_TRANSLATOR'], '--entries', os.environ['AT1_ENTRIES'],
               '--output', str(tmp_path / 'cli')]
    subprocess.run(command, check=True)
    binding = tmp_path / 'binding.json'
    binding.write_text('{"files":{},"files":{}}')
    with pytest.raises(ValueError, match='duplicate'):
        load_binding(binding)


def test_compiled_choices_use_the_desktop_coordinator(actual, tmp_path):
    out = tmp_path / 'choice'
    receipt = compile_until(out, 'pointer', raw=actual, elf=ELF)
    owner = 'ps2::at1_desktop_pointer::session().'
    for pc in (0x18bdd0, 0x18c0a8, 0x2bee10, 0x195d74):
        assert receipt['hooks'][f'{pc:08X}'] == {
            'event': 'before', 'callee': owner + 'before_instruction', 'result': 'continue',
            'arguments': ['cpu', 'pc', 'source_ram']}
    assert receipt['hooks']['0011E870'] == {
        'event': 'load', 'callee': owner + 'selector_pressed', 'result': 'value',
        'arguments': ['cpu', 'writable_source_ram', 'loaded']}
    assert (out / 'unit_0007.cpp').read_text().count('.selector_pressed(') == 1
