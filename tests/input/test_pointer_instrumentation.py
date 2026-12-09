"""Exact choice-only AOT hooks, input binding and fresh output validation."""
from __future__ import annotations
import importlib.util
from pathlib import Path
import shutil
import subprocess
import sys
import pytest
from retail_test_inputs import private_path

ROOT = Path(__file__).resolve().parents[2]
ELF = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
GENERATED = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_GENERATED')


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


from native_compilation_fixture import compilation, compile_until
from native_compilation import compile_native_sources
from aot_stage import load_binding
pointer = load('pointer_instrumenter', ROOT / 'tools/instrument_pointer_units.py')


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
        text = path.read_text()
        text = {
            'unit': lambda t: t + '// arbitrary complete-body drift\n',
            'duplicate': lambda t: t + '\nL_0018BDD0:\n',
            'missing': lambda t: t.replace('L_0011E830:', 'L_0011E831:'),
            'first': lambda t: t.replace('c.r[29].w[0] - 16u', 'c.r[29].w[0] - 32u', 1),
            'operand': lambda t: t.replace(pointer.READ_PREFIX+pointer.READ+pointer.AND,
                                            pointer.READ_PREFIX+pointer.READ+pointer.AND.replace('8192', '16384'), 1),
        }[drift](text)
        path.write_text(text)
    out = tmp_path / 'refused'
    with pytest.raises((ValueError, KeyError)):
        compile_native_sources(source, elf, ROOT / 'upstream/runtime', through='pointer').write(out)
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
        compile_native_sources(link, ELF, ROOT / 'upstream/runtime', through='pointer')
    with pytest.raises(ValueError, match='overlap'):
        product.write(actual / 'nested-refused')
    command = [sys.executable, str(ROOT / 'tools/native_compilation.py'),
               '--input', str(actual), '--elf', str(ELF), '--through', 'pointer',
               '--output', str(tmp_path / 'cli')]
    subprocess.run(command, check=True)
    binding = tmp_path / 'binding.json'
    binding.write_text('{"files":{},"files":{}}')
    with pytest.raises(ValueError, match='duplicate'):
        load_binding(binding)


def test_compiled_choices_use_the_desktop_coordinator(actual, tmp_path):
    out = tmp_path / 'choice'
    receipt = compile_until(out, 'pointer', raw=actual, elf=ELF)
    assert receipt['desktop_modal'] is True
    assert set(receipt['adapter_sources']) == set(pointer.DESKTOP_SOURCES)
    expected = {f'{pc:08X}' for pc in (*pointer.LABELS, 0x11e870)}
    assert expected <= set(receipt['hooks'])
    operand = 'ld32((c.r[15].w[0] - 5584u))'
    assert (out / 'unit_0007.cpp').read_text().count(pointer.desktop_selector_read(operand)) == 1
    for pc, (name, _) in pointer.LABELS.items():
        assert (out / name).read_text().count(pointer.call(pc)) == 1
