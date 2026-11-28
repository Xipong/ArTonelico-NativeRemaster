"""Actual native-retirement edits on the retail direct/layered author chain."""
import subprocess

from rendering.effects.effect_continuation_slices import add_state_slices, once


def add_plain_state_slices(units, body, emit, harness, f, e, hse):
    from instrument_authored_effect_units import graph_unit
    extra, harness, _, _, e_dispatch, e_entries, hse_tail = add_state_slices(
        units, body, emit, harness, f, e, hse)
    # Apply the real production transform to authenticated raw source. The
    # retirement oracle needs no diagnostic rewrite of this bound dispatcher.
    raw=(units/'unit_001F.cpp').read_text('ascii')
    observed=graph_unit('unit_001F.cpp',raw)
    for author in ('plain','layered'):
        observed=observed.replace(f'ps2::at1_authored_effect_ingress::stage_{author}(c)',
            '(fixture_staged && (ps2::at1_effect_graph_cut::stage_guest('
            '1,fixture_trace_frame,std::move(fixture_projection)),true))')
        finish=f'ps2::at1_effect_graph_cut::finish(c, ps2::at1_effect_graph_cut::Author::{author});'
        assert finish in observed
        observed=observed.replace(finish,
            '{ if (ps2::at1_effect_graph_cut::pending()) fixture_projection_proof = '
            'ps2::at1_effect_graph_cut::detail::continuation.proof; '+finish+' }')
    for author in ('wave','mode5'):
        observed=observed.replace(f'ps2::at1_authored_effect_ingress::stage_{author}(c)','false')
    dispatcher=body(observed,0x17e110,0x17e5f0)+body(observed,0x17f0bc,0x17f2a4)
    entries=[(183,0x17f0bc),(150,0x17e110)]
    # Resume via source-generated entry tables, with the original guest SP/RA.
    for name in ('0016','0009','000A'):
        table=f'const std::uint16_t entries_{name}'
        source=(units/f'unit_{name}.cpp').read_text('ascii')
        start=source.index(table)
        extra=source[start:source.index('\n};',start)+4]+extra
    harness=once(harness,'void unit_0009(Cpu&, unsigned, unsigned);',
        'void unit_0009(Cpu&, unsigned, unsigned);\n'
        'void unit_000A(Cpu&, unsigned, unsigned);\n'
        'void unit_0090(Cpu&, unsigned, unsigned);\n'
        'static bool fixture_yield_hse;\n')
    from rendering.effects.test_effect_projected_hse import retail_trig_slices
    first=harness.index('void unit_00B2(Cpu& c, unsigned entry, unsigned) {')
    last=harness.index('\n}\n',first)+3
    harness='#include <stdexcept>\n'+harness[:first]+retail_trig_slices(units)+harness[last:]
    hse_direct=graph_unit('unit_0009.cpp',(units/'unit_0009.cpp').read_text('ascii'))
    projected=graph_unit('unit_000A.cpp',(units/'unit_000A.cpp').read_text('ascii'))
    for pc in (0x127e40,0x128144,0x1284f8):
        anchor=f'\nL_{pc:08X}:\n'
        hook=f'    if (std::exchange(fixture_yield_hse,false)) {{ c.pc=0x{pc:08X}u | kUnwind; return; }}\n'
        if pc==0x127e40: hse_direct=once(hse_direct,anchor,anchor+hook)
        else: projected=once(projected,anchor,anchor+hook)
    hse_tail+=body(hse_direct,0x127a0c)
    identity=(units/'unit_0090.cpp').read_text('ascii')
    from hashlib import sha256
    identity_body=body(identity,0x341f68,0x341f90)
    # This witness retains even the identity helper's VU/register side
    # effects when direct HSE changes the active/context source matrices.
    assert sha256(('\n'+identity_body.rstrip()).encode()).hexdigest()=='e9ce926a9773f0e8b1129de8af006178aacf51d2309ab6f4b04881bea620a395'
    extra+=emit(0x90,identity,[(165,0x341f68)],[identity_body])
    extra+=emit(0xA,projected,[(1,0x128000)],
        [body(projected,0x128000,0x1287d8),body(projected,0x128f2c,0x12903c)])
    return extra,harness,dispatcher,entries,e_dispatch,e_entries,hse_tail


def replay_plain_gs(tmp_path):
    from rendering.effects.test_battle_hse_gif import FLAGS, HERE, source
    text=source().split('#include "gpu/setup.hpp"',1)[0]
    text=once(text,'void draw(State &s,const Vertex *vertices,int needed) {',
        'unsigned long long effect_draws{},effect_clears{},effect_transfers{};\n'
        'void draw(State &s,const Vertex *vertices,int needed) {\n'
        '    ++effect_draws; if ((s.prim&0x17)==6) ++effect_clears;\n')
    text=once(text,'void image_begin(State&){} void local_copy(State&){}',
        'void image_begin(State&){++effect_transfers;} void local_copy(State&){++effect_transfers;}')
    unit=tmp_path/'plain-gs.cpp'
    unit.write_text(text+(HERE/'effect_plain_continuation_gs.inc').read_text())
    binary=tmp_path/'plain-gs'
    subprocess.run(['g++',*FLAGS,'-Wno-unused-function',unit,'-o',binary],check=True,timeout=90)
    originals=sorted(tmp_path.glob('plain-*-original.gif.bin'))
    assert len(originals)==64
    for original in originals:
        stem=original.name.removesuffix('-original.gif.bin')
        subprocess.run([binary,original,tmp_path/f'{stem}-cut.gif.bin'],check=True,timeout=20)
