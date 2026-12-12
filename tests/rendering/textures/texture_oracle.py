"""Pinned texture authors and the corresponding native entry points."""
import os
from pathlib import Path

import pytest

from native_fixture_build import NativeProgram, ROOT, SANITIZERS
from retail_render_probe import texture_pc_function

RUNTIME = ROOT / 'upstream/runtime/runtime'
ENGINE = RUNTIME.parent / 'engine/include'


def texture_inputs(required, *others):
    raw = Path(os.environ.get('AT1_GENERATED', ''))
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not (raw / f'unit_{required}.cpp').is_file() or not elf.is_file():
        pytest.skip('requires exact retail ELF and raw AOT')
    units = {u: (raw / f'unit_{u}.cpp').read_text() for u in (required, *others, '008F')}
    return raw, elf, units


def author(body, name, source, lo, hi):
    lines = texture_pc_function(name, body(source, lo, hi), 'std::abort();')
    return '\n'.join(lines) + '\n'


def author_pair(body, name, original, native, lo, hi):
    return (author(body, 'retail_' + name, original, lo, hi)
            + author(body, 'native_' + name, native, lo, hi))


def build_texture_probe(binary, name, *, includes, sources=(), flags=(), no_pie=False):
    sanitizers = SANITIZERS if no_pie else tuple(f for f in SANITIZERS if f != '-no-pie')
    return NativeProgram(
        (*sources, Path(__file__).with_name(f'native_{name}_cpu.cpp')),
        includes=(RUNTIME / 'include', *includes),
        flags=(*flags, '-O1', '-g', *sanitizers), compiler='clang++',
    ).build(binary)
