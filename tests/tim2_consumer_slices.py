"""Exact source excerpts; every unselected control-flow edge traps."""
from aot_slices import dispatch_source, external_stubs, unit_source

def slices(folder,out):
    # Original bodies, not a synthetic loader/allocator implementation. The
    # instrumented 102298/10243c producer is taken from ACTUAL apply() output.
    ranges={
        '0000':[(0x100388,0x100404),(0x102298,0x1024f0),(0x10257c,0x102598),
                (0x102610,0x102748),(0x102a1c,0x102ef8),(0x103774,0x103ac4)],
        '0002':[(0x109E94,0x109F70),(0x109F70,0x10A064),(0x10A234,0x10A3A8)],
        '0003':[(0x10C8D4,0x10CAA8),(0x10CAA8,0x10CB58),(0x10D0B0,0x10D148),(0x10D520,0x10D804)],
        '008F':[(0x33E018,0x33E200)],
        '00B5':[(0x3d4ec8,0x3d50f8),(0x3d5350,0x3d5a38),(0x3d5acc,0x3d5cf0),
                (0x3d6b50,0x3d71a0),(0x3d7350,0x3d7508)],
        '00B6':[(0x3dbf38,None)],'00B7':[(0x3dc000,0x3dc218)],
        '0090':[(0x343bb0,0x343bc0)],'0093':[(0x34c108,0x34c170)],
    }
    parts=['#include "at1_room_objects_source.hpp"\n#include "at1_scene_lists.hpp"\n#include "at1_geometry.hpp"\n#include "at1_pack_members.hpp"\n#include "units.hpp"\nnamespace gen {\nusing namespace ps2;\n']
    units={}
    sources={unit:(folder/f'unit_{unit}.cpp').read_text() for unit in ranges}
    for unit,spans in ranges.items():
        source=sources[unit];body=''
        for lo,hi in spans:
            start=source.index(f'L_{lo:08X}:')
            end=source.index(f'L_{hi:08X}:') if hi else source.index('\n}',start)
            raw=source[start:end]
            body+=raw
        for pc in (0x100388,0x1003c0,0x10CAD0,0x10D520,0x10D7D0):
            body=body.replace(f'L_{pc:08X}:\n',f'L_{pc:08X}:\n    witness(c,0x{pc:x});\n')
        units[unit]=unit_source(source,unit,body)
    parts.extend(units.values())
    parts += [external_stubs(units,provided={'0001'}),'}\n',dispatch_source(sources)]
    out.write_text(''.join(parts))

