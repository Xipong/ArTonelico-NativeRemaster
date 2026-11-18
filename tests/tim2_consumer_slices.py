"""Exact source excerpts; every unselected control-flow edge traps."""
import hashlib
import re

def slices(folder,out):
    # Original bodies, not a synthetic loader/allocator implementation. The
    # instrumented 102298/10243c producer is taken from ACTUAL apply() output.
    ranges={
        '0000':[(0x100388,0x100404),(0x102298,0x1024f0),(0x10257c,0x102598),
                (0x102610,0x102748),(0x102a1c,0x102c0c),(0x103774,0x103ac4)],
        '0002':[(0x109E94,0x109F70),(0x109F70,0x10A064),(0x10A234,0x10A3A8)],
        '0003':[(0x10C8D4,0x10CAA8),(0x10CAA8,0x10CB58),(0x10D0B0,0x10D148),(0x10D520,0x10D804)],
        '008F':[(0x33E018,0x33E200)],
        '00B5':[(0x3d4ec8,0x3d50f8),(0x3d5350,0x3d5a38),(0x3d5acc,0x3d5cf0),
                (0x3d6b50,0x3d71a0),(0x3d7350,0x3d7508)],
        '00B6':[(0x3dbf38,None)],'00B7':[(0x3dc000,0x3dc218)],
        '0090':[(0x343bb0,0x343bc0)],'0093':[(0x34c108,0x34c170)],
    }
    parts=['#include "units.hpp"\nnamespace gen {\nusing namespace ps2;\n']
    refs=set();bindings={};bases={}
    for unit,spans in ranges.items():
        source=(folder/f'unit_{unit}.cpp').read_text();body=''
        for lo,hi in spans:
            start=source.index(f'L_{lo:08X}:')
            end=source.index(f'L_{hi:08X}:') if hi else source.index('\n}',start)
            raw=source[start:end]
            bindings[f'{unit}:{lo:08x}-{hi or 0:08x}']=hashlib.sha256(raw.encode()).hexdigest()
            body+=raw
        for pc in (0x100388,0x1003c0,0x10CAD0,0x10D520,0x10D7D0):
            body=body.replace(f'L_{pc:08X}:\n',f'L_{pc:08X}:\n    witness(c,0x{pc:x});\n')
        labels=set(re.findall(r'^(L_[0-9A-F]+):',body,re.M))
        missing=set(re.findall(r'goto (L_[0-9A-F]+);',body))-labels
        body+=''.join(f'\n{label}: throw std::runtime_error("unexecuted slice edge {label}");\n' for label in sorted(missing))
        table=re.search(r'const std::uint16_t entries_'+unit+r'\[4096\] = \{.*?\n\};',source,re.S)[0]
        cases=[(i,l) for i,l in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);',source) if l in labels]
        switch=''.join(f'case {i}u: goto {l};\n' for i,l in cases)
        refs.update(re.findall(r'\bunit_([0-9A-F]{4})\(c,',body))
        parts +=[table,f'\nvoid unit_{unit}(Cpu &c,std::uint32_t entry,std::uint32_t depth){{\ndispatch_entry:\nswitch(entry){{\n',
                 switch,f'default:throw std::runtime_error("unexecuted unit_{unit} entry "+std::to_string(entry));\n}}\n',body,'}\n']
        bases[unit]=int(re.search(r'^L_([0-9A-F]+):',source,re.M)[1],16)&~0x3fff
    for unit in sorted(refs-ranges.keys()-{'0001'}):
        parts.append(f'void unit_{unit}(Cpu &,std::uint32_t entry,std::uint32_t){{throw std::runtime_error("unexecuted unit_{unit}:"+std::to_string(entry));}}\n')
    parts +=['}\nvoid sliced_dispatch(Cpu &c,unsigned depth){switch(c.pc&~0x3fffu){\n']
    for unit,base in bases.items():
        parts.append(f'case 0x{base:x}: gen::unit_{unit}(c,gen::entries_{unit}[(c.pc-0x{base:x})>>2],depth);return;\n')
    parts +=['default:throw std::runtime_error("unexecuted sliced PC "+std::to_string(c.pc));}}\n']
    out.write_text(''.join(parts))
    return bindings

