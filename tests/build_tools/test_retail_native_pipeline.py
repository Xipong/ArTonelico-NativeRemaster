"""A retail translation must survive the same composed transforms as PLAYER."""
from pathlib import Path
import os
import subprocess


ROOT=Path(__file__).resolve().parents[2]


def test_retail_native_pipeline(raw_aot,tmp_path,monkeypatch):
    monkeypatch.syspath_prepend(str(ROOT/'tools'))
    from build_windows import NATIVE_API_TRANSFORMS, NATIVE_TRANSFORMS, native_stage_paths, run_native_stage

    elf=Path(os.environ['AT1_ELF'])
    final=tmp_path/'generated'

    def run(command):
        result=subprocess.run(command,cwd=ROOT,capture_output=True,text=True,timeout=90)
        assert result.returncode==0,result.stdout+result.stderr

    for mode,receipt,prior,output in native_stage_paths(raw_aot,final,NATIVE_TRANSFORMS):
        binding=None if mode in NATIVE_API_TRANSFORMS else tmp_path/(mode+'.json')
        run_native_stage(mode,ROOT/'tools'/f'instrument_{mode}_units.py',prior,output,
                         elf,receipt,binding,run,runtime=ROOT/'upstream/runtime')

    assert (final/'units.hpp').is_file()
    assert all((final/receipt).is_file() for _,receipt in NATIVE_TRANSFORMS)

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
