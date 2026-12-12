"""CPU fixture for source-bound Items list; exact original consumers, no game."""
from pathlib import Path
import os

import pytest

from items_kernel_sources import run_items_kernel
from items_list_sources import original_list_bodies
from native_compilation_fixture import compilation, compile_sources
from native_fixture_build import ROOT


def test_exact_items_instrumentation(tmp_path):
    product = compilation('recipe_pointer')
    source = product.files['unit_0071.cpp'].decode()
    hooks = product.stages['recipe_pointer']['hooks']
    for pc in (0x2c54a4, 0x2c4ca8, 0x2c54bc, 0x2c44cc, 0x2c479c, 0x2c4ad0):
        assert hooks[f'{pc:08X}'] == {
            'event': 'before', 'callee': 'ps2::at1_desktop_pointer::session().items_observe',
            'result': 'continue', 'arguments': ['cpu', 'pc', 'source_ram']}
    assert source.count('.items_observe(') == 6
    output = tmp_path / 'items'
    product.write(output)
    with pytest.raises(ValueError, match='raw translation'):
        compile_sources(output, Path(os.environ['AT1_ELF']))


def test_original_list_consumers(raw_aot):
    elf = Path(os.environ['AT1_ELF'])
    source = ((ROOT / 'tests/items_pointer_fixture.cpp').read_text() +
              (ROOT / 'tests/items_source_endpoints.hpp').read_text() +
              original_list_bodies(elf, raw_aot))
    run_items_kernel(source, elf, owners=(ROOT / 'native/at1_items_pointer.cpp',), optimization='-O1',
                     sanitize=os.environ.get('AT1_SYSTEM_MENU_SANITIZE') == '1')
