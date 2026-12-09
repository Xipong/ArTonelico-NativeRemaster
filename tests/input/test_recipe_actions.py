"""Recipe click, wheel and cancel against retail selectors and widescreen packet producers."""
import os
from pathlib import Path
import subprocess
import sys

import pytest
import recipe_source as original

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tests'))
sys.path.insert(0, str(ROOT / 'tools'))
from aot_stage import replace_once
from items_kernel_sources import build_kernel_fixture, WIDE_LIST_KERNEL_SOURCES, wide_list_producers
import instrument_recipe_pointer_units as recipe


def test_recipe_actions(tmp_path, raw_aot, wide_stage):
    elf = Path(os.environ['AT1_ELF'])
    bodies = original.retail_recipe_bodies(raw_aot, elf, recipe)
    common='ps2::at1_desktop_pointer::session().recipe_observe(c,ps2::at1_recipe_pointer::Seam::'
    bodies=replace_once(bodies,' check(bridge.row_draw(ram(),{0x117e68,c.r[29].w[0],c.r[21].w[0]}),"post-render row capture");',common+'row_rendered,ram());')
    bodies=replace_once(bodies,' check(bridge.finish_draw(ram(),{0x142704,c.r[17].w[0],c.r[29].w[0]},snapshot),"finish original list render");',common+'list_rendered,ram());')
    bodies=replace_once(bodies,'L_00142338:\n','L_00142338:\n'+common+'list_begin,ram());\n')
    bodies=replace_once(bodies,'L_003132E8:\n','L_003132E8:\n'+common+'before_mapping,ram());\n')
    a,b=bodies.index('void input_native(Cpu &c,'),bodies.index('void accept_native(Cpu &c,')
    selector=original.part((raw_aot/'unit_0007.cpp').read_text(),0x11e830,0x11efbc)
    anchor=recipe.PREFIX+recipe.READ+recipe.SUFFIX
    assert selector.count(anchor)==1
    selector=selector.replace(anchor,recipe.PREFIX+'    set32(c.r[15],ps2::at1_desktop_pointer::session().selector_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30)));\n'+recipe.SUFFIX)
    cancel_read='    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));\n    c.r[15].d[0] = c.r[15].d[0] & 16384ull;'
    assert selector.count(cancel_read)==1
    selector=selector.replace(cancel_read,cancel_read.replace('ld32((c.r[15].w[0] - 5584u))','ps2::at1_desktop_pointer::session().selector_cancel_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30))'))
    bodies=bodies[:a]+original.wrap('input_native',selector)+bodies[b:]
    # These raw units were fully hashed by the reused source fixture above.
    u10=(raw_aot/'unit_0010.cpp').read_text();u84=(raw_aot/'unit_0084.cpp').read_text();u86=(raw_aot/'unit_0086.cpp').read_text()
    bodies='void list_input(Cpu&,unsigned,unsigned);void list_enable(Cpu&,unsigned,unsigned);void recipe_list_input(Cpu&,unsigned,unsigned);void input_native(Cpu&,unsigned,unsigned);\n'+bodies
    bodies=replace_once(bodies,'void unit_0007(Cpu &c,unsigned e,unsigned d) {','void unit_0007(Cpu &c,unsigned e,unsigned d) {if(e==135){input_native(c,0,d);return;}')
    bodies=replace_once(bodies,'void unit_0010(Cpu &c,unsigned e,unsigned) {','void unit_0010(Cpu &c,unsigned e,unsigned d) {if(e==221){list_input(c,0,d);return;}if(e==289){list_enable(c,0,d);return;}')
    bodies=replace_once(bodies,'void unit_0086(Cpu &c,unsigned e,unsigned d) {','void unit_0086(Cpu &c,unsigned e,unsigned d) {if(e==319){recipe_list_input(c,0,d);return;}')
    for name,text,lo,hi in [('list_input',u10,0x142294,0x142338),('list_enable',u10,0x14302c,0x14305c),('recipe_list_input',u86,0x31add8,0x31adf4)]:bodies+=original.wrap(name,original.part(text,lo,hi))
    branch=original.part(u84,0x31341c,0x313464)
    stop='    set32(c.r[15], ld32((c.r[19].w[0] + 2384u)));'
    assert branch.count(stop)==1
    branch=branch[:branch.index(stop)]+'throw std::runtime_error("unexpected crafting confirmation path");\n'+original.part(u84,0x313558,0x31357c)
    branch=replace_once(branch,'L_00313558:\n','L_00313558:\n'+common+'recipe_return,ram());\n')
    bodies+=original.wrap('recipe_cancel_consumer',branch)

    bodies += wide_list_producers(wide_stage, elf)
    bodies=replace_once(bodies,'void unit_0005(Cpu &c,unsigned e,unsigned d) {','void unit_0005(Cpu &c,unsigned e,unsigned d) {\n if(e==24){caps(c,d);return;}if(e==39){fill(c,d);return;}')
    bodies=replace_once(bodies,'if(e==270) {c.pc=c.r[31].w[0];return;}','if(e==270) {if(packet_mode)strip(c,d);else c.pc=c.r[31].w[0];return;}')
    for pc,seam in ((0x317488,'allocation_ready'),(0x312ec8,'recipe_enter'),(0x313558,'recipe_return'),(0x317490,'allocation_retire')):
      bodies+=f'void seam_{pc:x}(Cpu &c){{'+common+seam+',ram());}\n'
    source = tmp_path / 'recipe-actions.cpp'
    binary = tmp_path / 'recipe-actions'
    source.write_text(original.desktop_program(bodies, wide_packets=True))
    build_kernel_fixture(source, binary, WIDE_LIST_KERNEL_SOURCES,
                         ['-DAT1_TEST_WIDE_PACKETS', '-O0', '-Wno-attributes'],
                         sanitize=os.environ.get('AT1_SYSTEM_MENU_SANITIZE') == '1')
    failures = []
    for arguments in ((), ('wheel',), ('cancel',)):
        result = subprocess.run([binary, elf, *arguments], timeout=60)
        if result.returncode:
            failures.append((arguments or ('click',), result.returncode))
    assert not failures, failures


def test_checked_replacement_rejects_missing_or_duplicate():
    assert replace_once('abc', 'b', 'x') == 'axc'
    for text in ('ac', 'abbc'):
        with pytest.raises(ValueError):
            replace_once(text, 'b', 'x')
