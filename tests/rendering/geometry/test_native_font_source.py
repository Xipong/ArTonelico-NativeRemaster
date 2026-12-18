"""Retail source writers are the oracle for native font geometry and state."""
from rendering.geometry.geometry_probe import HERE, check_screen_writer, writer_function, writer_inputs, writer_parts
from native_compilation_fixture import planned_sources
from aot_stage import source_block_with_newline as body


def test_native_font_source(tmp_path):
    raw, elf = writer_inputs()
    units = {f'unit_{unit}.cpp': (raw / f'unit_{unit}.cpp').read_text()
             for unit in ('0001', '0003', '0006', '000C', '00B4', '00B5')}
    native = planned_sources(raw, elf, ('screen',), output=tmp_path)
    function = writer_function(units)
    parts = list(writer_parts(function, units, native, (
        ('0003',0x10f6a4,0x10f7e0,'bar'),
        ('0006',0x11a000,0x11a1cc,'numbers'),
        ('000C',0x131c2c,0x131f14,'glyphs'),
        ('000C',0x13288c,0x1329f4,'rectangle'),
    )))
    for unit,lo,hi,label in (
        ('00B4',0x3d25e8,0x3d2680,'unsigned_float'),
        ('00B5',0x3d4950,0x3d49a8,'classify_float'),
    ):
        parts.append(function('oracle_'+label,body(units[f'unit_{unit}.cpp'],lo,hi),lo,hi))
    (tmp_path/'font_aot.inc').write_text('\n'.join(parts))
    check_screen_writer(tmp_path, HERE / 'native_font_source_cpu.cpp', elf,
                        'PASS source font', widescreen=True)
