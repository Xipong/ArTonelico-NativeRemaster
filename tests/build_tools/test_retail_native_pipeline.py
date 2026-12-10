"""A retail translation must survive the same composed transforms as PLAYER."""
from pathlib import Path
import os


ROOT=Path(__file__).resolve().parents[2]


def test_retail_native_pipeline(raw_aot,tmp_path,monkeypatch):
    monkeypatch.syspath_prepend(str(ROOT/'tools'))
    from build_windows import compile_native_sources
    from aot_stage import COMPILATION_RECEIPT, NATIVE_STAGES

    elf=Path(os.environ['AT1_ELF'])
    final=tmp_path/'generated'

    product = compile_native_sources(raw_aot, elf, ROOT / 'upstream/runtime',
        translator=Path(os.environ['AT1_TRANSLATOR']), entries=Path(os.environ['AT1_ENTRIES']))
    product.write(final)

    assert (final/'units.hpp').is_file()
    assert list(product.stages) == list(NATIVE_STAGES)
    assert (final / COMPILATION_RECEIPT).is_file()
    assert {path.name for path in final.iterdir()} == {*product.files, COMPILATION_RECEIPT}

    # A whole-RAM borrow in any generated hook joins unrelated pending captures.
    broad_borrows = [unit.name for unit in final.glob('unit_*.cpp')
                     if 'PS2_RAM' in unit.read_text()]
    assert not broad_borrows, broad_borrows

    selector = (final/'unit_0007.cpp').read_text()
    command_read = 'ps2::at1_desktop_pointer::session().selector_pressed(c, ps2::writable_guest_source_ram(), ld32((c.r[15].w[0] - 5584u)))'
    assert selector.count(command_read) == 1
    assert 'ps2::at1_battle_pointer::scoped_read(c, ' + command_read not in selector
    target = (final/'unit_0038.cpp').read_text()
    assert 'ps2::at1_battle_pointer::scoped_read(c, ld32((c.r[15].w[0] - 5584u)))' in target
