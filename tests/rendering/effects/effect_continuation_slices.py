"""Private executable witness: retail allocator, HSE refs and scoped draw writers.

The heap-node provider, DMA submit/wait, and libm remain
explicit fixture boundaries. Allocation/list/page bookkeeping and shadow
writes are actual generated EE instructions, not returns from a mock allocator.
"""
from hashlib import sha256
import re
import subprocess

_PINS = {
    0: '4566c21df23810deb4bb865c35c2b32dde770231827765a064b560fcd4eed9ba',
    3: '388d3bed0cf590d7bade1a6025fd7628878939064b85e02234017ca4eda6548b',
    0x8B: 'be84dac6e1ef5e9a0674251e87e19d0bcc007f8cfce39bedaca6679d3c51b8a6',
    0x8F: '52d759c7dbeb77d99a95ad003109abb681addca819c889e8a5f6b2cea12a9c53',
}


def once(source, before, after):
    assert source.count(before) == 1, before
    return source.replace(before, after, 1)


def cut_projected_writer(source):
    from instrument_authored_effect_units import graph_unit
    source = graph_unit('unit_0016.cpp',source)
    start = source.index('\nL_00158038:\n')
    end = source.index('\nL_00158040:\n', start)
    branch = '    if (c.r[2].d[0] != 0ull) { c.r[16].d[0] = ld64((c.r[29].w[0] + 80u));  goto L_00158108; }'
    guarded = branch.replace('if (c.r[2].d[0]',
                 'if ((fixture_skip_projector && ps2::at1_effect_graph_cut::suppress_projected_wave(c)) || c.r[2].d[0]')
    return source[:start] + once(source[start:end], branch, guarded) + source[end:]


def replay_gs(tmp_path):
    from rendering.effects.test_battle_hse_gif import FLAGS, HERE, source
    text = source().split('#include "gpu/setup.hpp"', 1)[0]
    text = once(text, 'void draw(State &s,const Vertex *vertices,int needed) {', '''
unsigned long long effect_draws{},effect_clears{},effect_transfers{};
void draw(State &s,const Vertex *vertices,int needed) {
    ++effect_draws;
    if ((s.prim&0x17)==6) ++effect_clears;
''')
    text = once(text, 'void image_begin(State&){} void local_copy(State&){}',
                'void image_begin(State&){++effect_transfers;} void local_copy(State&){++effect_transfers;}')
    unit = tmp_path/'mode17_gs.cpp'
    unit.write_text(text+(HERE/'effect_continuation_gs.inc').read_text())
    exe = tmp_path/'mode17_gs'
    subprocess.run(['g++', *FLAGS, '-Wno-unused-function', str(unit), '-o', str(exe)], check=True, timeout=90)
    originals = sorted(tmp_path.glob('mode*-original.gif.bin'))
    assert len(originals) == 10  # both band axes and both wave subtypes of mode 10
    for original in originals:
        stem = original.name.removesuffix('-original.gif.bin')
        subprocess.run([exe, original, tmp_path/f'{stem}-projection-reuse.gif.bin',
                        tmp_path/f'{stem}-pre-store-cut.gif.bin'], check=True, timeout=20)


def replay_mode5_gs(tmp_path):
    from rendering.effects.test_battle_hse_gif import FLAGS, HERE, source
    text = source().split('#include "gpu/setup.hpp"', 1)[0]
    text = once(text, 'void draw(State &s,const Vertex *vertices,int needed) {', '''
unsigned long long effect_draws{},effect_clears{},effect_transfers{};
std::vector<std::array<std::uint64_t,6>> effect_materials;
void draw(State &s,const Vertex *vertices,int needed) {
    ++effect_draws;
    if ((s.prim&0x17)==6) ++effect_clears;
    else {
        const auto &context=s.ctx[(s.prim>>9)&1];
        const std::array<std::uint64_t,6> value{s.prim,context.frame,context.zbuf,context.test,context.alpha,context.tex0};
        if (effect_materials.empty() || effect_materials.back()!=value) effect_materials.push_back(value);
    }
''')
    text = once(text, 'void image_begin(State&){} void local_copy(State&){}',
                'void image_begin(State&){++effect_transfers;} void local_copy(State&){++effect_transfers;}')
    unit = tmp_path/'mode5_gs.cpp'
    unit.write_text(text+(HERE/'effect_mode5_gs.inc').read_text())
    exe = tmp_path/'mode5_gs'
    subprocess.run(['g++', *FLAGS, '-Wno-unused-function', str(unit), '-o', str(exe)], check=True, timeout=90)
    subprocess.run([exe, tmp_path/'mode5-original.gif.bin', tmp_path/'mode5-cut.gif.bin'], check=True, timeout=20)


def add_mode5_state_slices(units, body, emit, harness, f, e, hse):
    return add_state_slices(units, body, emit, harness, f, e, hse, mode=5)


def add_state_slices(units, body, emit, harness, f, e, hse, *, mode=17):
    def raw(n):
        source = (units/f'unit_{n:04X}.cpp').read_bytes()
        assert sha256(source).hexdigest() == _PINS[n]
        return source.decode('ascii')

    start = harness.index('void unit_0000(')
    end = harness.index('void unit_0001(', start)
    harness = harness[:start]+harness[end:]
    old = 'void unit_0003(Cpu& c, unsigned, unsigned) { assert(typed); c.pc=c.r[31].w[0]; }'
    assert harness.count(old) == 1
    harness = harness.replace(old, '#include "effect_continuation_boundaries.inc"')
    harness = re.sub(r'(slow_\w+\(std::uint32_t)([^)]*\) \{) std::abort\(\);',
                     r'\1 address\2 std::fprintf(stderr,"unmodeled address %08x at %s\\n",address,__func__); std::abort();', harness)
    harness = harness.replace('void dispatch(Cpu&, unsigned, unsigned) { std::abort(); }',
                              'void dispatch(Cpu& c, unsigned, unsigned) { std::fprintf(stderr,"unexpected dispatch %08x\\n",c.pc); std::abort(); }')
    harness = '#include "at1_effect_graph_cut.hpp"\n'+harness
    harness = once(harness, 'void unit_008F(Cpu& c, unsigned, unsigned) { assert(typed); c.pc=c.r[31].w[0]; }',
                   'void unit_008F(Cpu&, unsigned, unsigned);')
    allocator, shadow, arena, clear = map(raw, (0, 3, 0x8B, 0x8F))
    clear_writer = body(clear, 0x33d8c8, 0x33d9d0)
    for offset in (56, 72):
        op = f'st64((c.r[6].w[0] + {offset}u), c.r[5].d[0]);'
        clear_writer = once(clear_writer, op, op.replace('c.r[5].d[0]', 'ps2::at1_effect_graph_cut::clear_address(c,c.r[5].d[0])'))
    extra = ''.join([
        emit(0, allocator, [(124, 0x100cf4), (135, 0x100ffc)], [body(allocator, 0x100cf4, 0x1012d4)]),
        emit(3, shadow, [(173, 0x10d908), (175, 0x10d954), (203, 0x10df5c), (209, 0x10e194), (227, 0x10e5ec), (229, 0x10e6b8),
                         (231, 0x10e79c), (233, 0x10e8f8), (235, 0x10e9d0), (247, 0x10ecbc),
                         (249, 0x10ecdc), (251, 0x10ed04)],
             [body(shadow, a, b) for a, b in [(0x10d908, 0x10d980), (0x10df5c, 0x10e264),
                                             (0x10e5ec, 0x10eb08), (0x10ecbc, 0x10ed3c)]]),
        emit(0x8B, arena, [(329, 0x32fcf8), (333, 0x32fec8)], [body(arena, 0x32fcf8, 0x32ff30)])
        .replace('switch(entry)', 'if (heap_node_boundary(c,entry)) return;\nswitch(entry)', 1),
        emit(0x8F, clear, [(98,0x33d180), (115,0x33d6e0), (118,0x33d8c8), (211,0x33efc0)],
             [body(clear,0x33d180,0x33d190), body(clear,0x33d6e0,0x33d8c8), clear_writer,
              body(clear,0x33efc0,0x33f088)])
        .replace('switch(entry)', 'if (entry==132 || entry==253) { c.pc=c.r[31].w[0]; return; }\nswitch(entry)', 1),
    ])
    pre = body(f, 0x17f0bc, 0x17f15c)
    # Retain the actual internal AOT tables as well as the ELF dispatch table.
    # The oracle chooses the axis via retail instructions, never the native
    # classifier used by the candidate. Any unsupported route still aborts.
    def entries(source, suffix):
        start = source.index(f'const std::uint16_t entries_{suffix}')
        return source[start:source.index('\n};', start)+4]
    old_start = harness.index('static constexpr auto entries_001E=')
    old_end = harness.index('}();',old_start)+4
    harness = harness[:old_start]+entries(e,'001E')+harness[old_end:]
    harness = harness.replace('#include "effect_source_slices.inc"',
                              entries(f,'001F')+'\n#include "effect_source_slices.inc"')
    branch_pc, return_pc, branch_slot, return_slot, callee_slot = (
        (0x17f1a0,0x17f1a8,188,189,169) if mode==5 else (0x17f23c,0x17f24c,196,197,160))
    branch_end = 0x17f1b0 if mode==5 else 0x17f254
    author = ', ps2::at1_effect_graph_cut::Author::mode5' if mode==5 else ''
    authored = once(body(f, branch_pc, branch_end),
                  f'if (depth < kMaxDepth) unit_001F(c, {callee_slot}u, depth + 1u);',
                  'if (depth < kMaxDepth) { '
                  'if (fixture_staged) ps2::at1_effect_graph_cut::stage_guest(1,fixture_trace_frame,std::move(fixture_projection)); '
                  f'ps2::at1_effect_graph_cut::Scoped cut(c, fixture_staged, true{author}); unit_001F(c, {callee_slot}u, depth + 1u); '
                  f'if (c.pc == 0x{return_pc:08X}u) {{ fixture_projection_proof = ps2::at1_effect_graph_cut::detail::continuation.proof; '
                  f'ps2::at1_effect_graph_cut::finish(c{author}); }} }}')
    authored = once(authored, f'L_{return_pc:08X}:\n', f'L_{return_pc:08X}:\n'
                  '    if (ps2::at1_effect_graph_cut::pending()) fixture_projection_proof = ps2::at1_effect_graph_cut::detail::continuation.proof;\n'
                  f'    ps2::at1_effect_graph_cut::finish(c{author});\n')
    branch = pre+'std::abort();\n'
    dispatch = [(183,0x17f0bc),(return_slot,return_pc)]
    wrappers = [(209,0x17995c),(331,0x17b07c),(370,0x17bd10)]
    if mode!=5:
        branch += body(f,0x17f1b0,0x17f1bc)+body(f,0x17f21c,0x17f22c)+'std::abort();\n'
        dispatch += [(190,0x17f1b0),(193,0x17f21c)]
        wrappers += [(227,0x179d38)]
    branch += authored+body(f,0x17f270,0x17f2a4)
    hse_tail = body(hse, 0x126410, 0x126f18)
    op = '    st64((c.r[13].w[0] + 8u), c.r[15].d[0]);\n'
    assert hse_tail.count(op)==2
    hse_tail = hse_tail.replace(op, op.replace('c.r[15].d[0]', 'ps2::at1_effect_graph_cut::hse_regs(c,c.r[15].d[0])'))
    return extra, harness, branch, dispatch, body(e,0x17995c,0x1799b0), wrappers, hse_tail


def force_projected_yield(text):
    # Take the original branch/return once, without lowering the instruction
    # budget for unrelated calls or fabricating any saved guest registers.
    pc = '0017BD10' if 'L_0017BB2C:' in text else '0017C128'
    point = f'if (c.budget < 0 && preempt(c)) {{ c.pc = 0x{pc}u | kUnwind; return; }}'
    return once(text, point, point.replace('c.budget < 0 && preempt(c)',
        'std::exchange(fixture_yield_projected,false) || (c.budget < 0 && preempt(c))'))
