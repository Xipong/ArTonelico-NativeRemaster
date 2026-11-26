"""Pinned mode-37 producer, immutable image overlay and original GS states."""
from hashlib import sha256
from pathlib import Path
import re
import subprocess

from effect_continuation_slices import once


def extend_unit(source, number, raw, blocks):
    """Append authenticated disjoint bodies to an already sliced unit."""
    start = source.index(f'void unit_{number:04X}(')
    match = re.search(r'\nvoid unit_[0-9A-F]+\(', source[start:])
    end = start+match.start()+1 if match else len(source)
    unit = source[start:end]
    labels = set(re.findall(r'^L_([0-9A-F]+):', ''.join(blocks), re.M))
    cases = ''.join(f'case {slot}: goto L_{pc};' for slot, pc in
                    re.findall(r'case (\d+)u: goto L_([0-9A-F]+);', raw) if pc in labels)
    unit = once(unit, 'switch(entry){', 'switch(entry){'+cases)
    tail = unit.rindex('std::abort();}')
    unit = unit[:tail]+''.join(blocks)+unit[tail:]
    return source[:start]+unit+source[end:]


def offset_state_slices(units, body, emit, harness, f, e, hse):
    from effect_plain_continuation_slices import add_plain_state_slices
    extra, harness, dispatch, entries, e_dispatch, e_entries, hse_tail = add_plain_state_slices(
        units, body, emit, harness, f, e, hse)
    raw_e = (units/'unit_001E.cpp').read_text('ascii')
    raw_f = (units/'unit_001F.cpp').read_text('ascii')
    shadow = (units/'unit_0003.cpp').read_text('ascii')
    # Complete identity is checked by the shared fixture before slicing;
    # these additional bodies bind the new producer and destination mask.
    for source, lo, hi, pin in (
        (raw_e, 0x179ea0, 0x17a418, '94492f1ada8a5b488e7091ddbb8cb2f52f278fd4c2510bea43f02d43cf81970f'),
        (raw_f, 0x17f050, 0x17f084, 'd93768ec4d57a965324aed429cdc22634f7d6de0423b8be528f108641b30aabd'),
        (shadow, 0x10ddf0, 0x10de48, '9153adf52f35031bea4b39ec8ee1368b651d063c4a2019b21df7777c9bd6edba'),
    ):
        assert sha256(('\n'+body(source, lo, hi).rstrip()).encode('ascii')).hexdigest() == pin
    e_dispatch += body(raw_e, 0x179ea0, 0x17a418)
    e_entries += [(241, 0x179ea0)]
    dispatch = body(raw_f, 0x17f050, 0x17f084)+dispatch
    dispatch=once(dispatch,'Scoped effect_cut(c, false, true, ps2::at1_effect_graph_cut::Author::offset)',
        'Scoped effect_cut(c, (fixture_staged && (ps2::at1_effect_graph_cut::stage_guest(1),true)), '
        'true, ps2::at1_effect_graph_cut::Author::offset)')
    entries += [(179, 0x17f050)]
    extra = extend_unit(extra, 3, shadow, [body(shadow, 0x10ddf0, 0x10de48),
                                         body(shadow, 0x10e490, 0x10e5ec)])
    return extra, harness, dispatch, entries, e_dispatch, e_entries, hse_tail


def prepare_offset_retail(tmp_path):
    import os
    from test_effect_recipe import prepare_mode17_retail
    elf = prepare_mode17_retail(tmp_path, offset_state_slices, plain=True, plain_continuation=True)
    units = Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
    raw = (units/'unit_0004.cpp').read_text('ascii')
    first, last = raw.index('\nL_00111844:\n'), raw.index('\nL_001119F0:\n')
    block = raw[first:last]
    assert sha256(block.encode('ascii')).hexdigest() == 'bd14770a7aeaff84cd2c93af7a68a7ac2945213b2ff7cdc60bfbb1d2dc4c5e4f'
    from instrument_authored_effect_units import graph_unit
    observed=graph_unit('unit_0004.cpp',raw)
    block=observed[observed.index('\nL_00111844:\n'):observed.index('\nL_001119F0:\n')]
    path = tmp_path/'effect_source_slices.inc'
    source = extend_unit(path.read_text('ascii'), 4, raw, [block.lstrip('\n')+'\n'])
    # Keep the earlier immutable source-observation hooks at writer entry;
    # replace only this authenticated store block with its production cut.
    source=once(source,raw[raw.index('L_00111A4C:\n'):raw.index('L_00111AC0:\n')],
        observed[observed.index('L_00111A4C:\n'):observed.index('L_00111AC0:\n')])
    source = once(source, 'L_00111844:\n', 'L_00111844:\n    observe_offset_overlay(c);\n')
    source = once(source, 'L_00126328:\n', 'L_00126328:\n    observe_offset_hse(c);\n')
    source = once(source, 'L_001118A0:\n', 'L_001118A0:\n'
        '    if (std::exchange(offset_yield,false)) { c.pc=0x001118a0u | kUnwind; return; }\n')
    start=raw.index('const std::uint16_t entries_0004')
    source=raw[start:raw.index('\n};',start)+4]+source
    path.write_text(source, encoding='ascii')
    return elf


def replay_offset_gs(tmp_path):
    from test_battle_hse_gif import FLAGS, HERE, source
    text = '#include <cassert>\n'+source().split('#include "gpu/setup.hpp"', 1)[0]
    text = once(text, 'void draw(State &s,const Vertex *vertices,int needed) {', '''
std::vector<std::array<std::uint64_t,9>> offset_materials;
struct OffsetPrimitive {
    std::uint64_t prim,texa;
    Context context;
    std::array<Vertex,3> vertices;
    int needed;
};
std::vector<OffsetPrimitive> offset_primitives;
void draw(State &s,const Vertex *vertices,int needed) {
    const auto &context=s.ctx[(s.prim>>9)&1];
    offset_materials.push_back({s.prim,context.frame,context.zbuf,context.test,
        context.alpha,context.tex0,context.tex1,context.clamp,s.texa});
    assert(needed<=3);
    OffsetPrimitive primitive{s.prim,s.texa,context,{},needed};
    std::copy_n(vertices,needed,primitive.vertices.begin());
    offset_primitives.push_back(primitive);
''')
    unit = tmp_path/'offset-gs.cpp'
    unit.write_text(text+(HERE/'effect_offset_gs.inc').read_text())
    binary = tmp_path/'offset-gs'
    subprocess.run(['g++', *FLAGS, '-Wno-unused-function', '-I', HERE, unit, '-o', binary], check=True, timeout=90)
    originals = sorted(tmp_path.glob('offset-*-original.gif.bin'))
    assert originals
    subprocess.run([binary, *originals], check=True, timeout=30)
