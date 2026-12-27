"""Actual name/UI/desktop/HSE compilation prefix; no GPU or game execution."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import os
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from native_compilation_fixture import compilation, assert_raw_mutations_rejected
from native_fixture_build import NativeProgram, SANITIZERS


@pytest.fixture(scope='module')
def predecessor():
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    product=compilation('texture_label',elf=elf)
    sources = {name: product.files[name].decode()
               for name in ('unit_0001.cpp', 'unit_0005.cpp', 'unit_0006.cpp')}
    return sources, product.stages['texture_label'], elf.read_bytes(), product


def test_composed_caption_binding_authenticates_current_sources(predecessor, tmp_path):
    sources, metadata, _, product = predecessor
    assert metadata['source_bindings'] == {'caption_draw': '001147E8', 'startup': '00118B90'}
    assert sources['unit_0005.cpp'].count('#include "at1_texture_label_bindings.hpp"') == 1
    assert sources['unit_0006.cpp'].count('#include "at1_texture_label_startup.hpp"') == 1
    for name in metadata['assets']:
        (tmp_path/name).write_bytes(product.files[name])
    binary = NativeProgram(
        sources=('tests/ui/native_caption_binding_identity.cpp', 'tests/ui/native_caption_binding_startup.cpp'),
        includes=(tmp_path, 'native', 'upstream/runtime/runtime/include'),
        flags=('-O1', *SANITIZERS),
    ).build(tmp_path/'binding')
    subprocess.run([binary], check=True, timeout=30)
    # Mutate an actual raw producer, not an already transformed stage. The
    # raw admission boundary rejects changed decoder output, independently
    # of whether any subsequently generated observer would have worked.
    raw = product.original['unit_0005.cpp']
    marker = b'L_001147E8:\n'
    assert marker in raw
    changed = raw.replace(marker, marker + b'    c.budget -= 1;\n', 1)
    assert_raw_mutations_rejected(tmp_path,[('unit_0005.cpp',changed)],raw=product.origin)
