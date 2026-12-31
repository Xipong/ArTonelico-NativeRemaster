"""Execute retail and native primitive authors against the same source values."""
from rendering.geometry.geometry_probe import HERE, check_screen_writer, writer_function, writer_inputs, writer_parts
from retail_render_probe import load_stage

instrument = load_stage('instrument_screen_primitive_units')
from aot_stage import source_block_with_newline as body


def test_primitive_order_table(tmp_path):
    from native_compilation_fixture import planned_sources
    raw, elf = writer_inputs()
    name = 'unit_000B.cpp'
    native = planned_sources(raw, elf, ('screen',))[name]
    parts = []
    for role, source in [('oracle', (raw/name).read_text()), ('native', native)]:
        build = body(source, 0x12ec28, 0x12ec9c)
        walk = body(source, 0x12ed70, 0x12eda4)
        if role == 'native':
            assert 'link_empty_buckets(c)' in build
            assert 'visit_empty_buckets(c)' in walk
        # Stop on entry to any other handler. Leave the actual table read,
        # indirect jump, empty handler and both preemptible backedges intact.
        jump = 'c.pc = t; if (t - 0x0012C000u'
        assert walk.count(jump) == 1
        walk = walk.split(jump)[0] + 'c.pc = t; if (t != 0x12f918) return; }\n'
        walk += body(source, 0x12f918, 0x12f920) + '\nL_0012F920: return;'
        parts += [f'void {role}_build(Cpu &c) {{\n{build}\n}}',
                  f'void {role}_walk(Cpu &c) {{\n{walk}\n}}']
    (tmp_path/'order_table.inc').write_text('\n'.join(parts))
    check_screen_writer(tmp_path, HERE / 'order_table_cpu.cpp', elf, 'PASS primitive order table')


def test_native_primitive_source(tmp_path):
    raw, elf = writer_inputs()
    image = elf.read_bytes()
    sources={name:(raw/name).read_text() for name in (*instrument.UNITS,'unit_0001.cpp')}
    native={name:instrument.instrument_unit(name,source,image) for name,source in sources.items()}
    writer = writer_function(sources)

    def function(label,block,entry,exit):
        block=block.replace('[[clang::musttail]] return unit_000A(c, 1u, depth);','goto L_00128000;')
        block=block.replace('[[clang::musttail]] return unit_000A(c, 26u, depth);','goto L_00128728;')
        return writer(label,block,entry,exit)

    parts = list(writer_parts(function, sources, native, (
        ('0003',0x10f0e8,0x10f374,'border'),('0003',0x10f4f8,0x10f6a4,'strip'),
        ('0004',0x1120b8,0x1122a8,'stq'),('000B',0x12cd90,0x12d158,'fog'),
    )))
    for kind,tree in (('oracle',sources),('native',native)):
        nine,ten=tree['unit_0009.cpp'],tree['unit_000A.cpp']
        rectangle=instrument.interval(nine,0x127ee0,0x128000)+body(ten,0x128000,0x128080)
        # The shared loop boundary is the output's terminal observation, not
        # part of a second invocation. Retain the depth-override return too.
        rectangle+='\nL_00128724:\n    set32(c.r[14],ld32(c.r[29].w[0]+208));\n'
        parts.append(function(kind+'_hse_rectangle',rectangle,0x127ee0,0x128728))
        strip=body(ten,0x1281e4,0x12832c)+body(ten,0x1286a0,0x128728)
        parts.append(function(kind+'_hse_strip',strip,0x1281e4,0x128728))
        parts.append(function(kind+'_hse_rotated',body(ten,0x128598,0x128728),0x128598,0x128728))
    (tmp_path/'primitive_aot.inc').write_text('\n'.join(parts))
    check_screen_writer(tmp_path, HERE / 'native_primitive_source_cpu.cpp', elf,
                        'PASS source primitives')
