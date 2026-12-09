"""Publish completed surface rectangles, strips and indexed quads natively."""
from hashlib import sha256
from instrument_effect_asset_units import body
from instrument_screen_font_units import exact,retired
from aot_stage import require_retail_elf, retired_labels

SOURCES=(
    (0x1119f0,0x111b00,'a403d7ddda0497268280a9065cc1763724f8e69aad9da5486083fb13d04fee77',False),
    (0x111f58,0x1120b8,'4f5ad45af21c1825eec7e48d94e6caf4f8c2c6d1675fb592b2ad437b161f27e7',True),
    (0x1122a8,0x112538,'93b79dc00b05840d64ea237215796428e3299040cffe597d695d8b1fdfaafc05',None),
)


def instrument_unit(name,text,elf):
    if name!='unit_0004.cpp':return text
    require_retail_elf(elf)
    for lo,hi,aot_pin,strip in SOURCES:
        old=body(text,lo,hi)
        if sha256(old.encode('ascii')).hexdigest()!=aot_pin:
            raise ValueError(f'native surface geometry complete source drift at {lo:#x}')
        if strip is None:
            start='\nL_001122A8:\n'
            new=exact(old,start,start+
                '    if (std::int16_t(ld16(c.r[5].w[0]+4))==4) {\n'
                '        ps2::at1_surface_geometry_source::indexed_quad(c,c.r[5].w[0],true);\n'
                '        c.pc=c.r[31].w[0]; return;\n    }\n')
            obsolete=new[new.index('\nL_0011234C:'):]
            new=exact(new,obsolete,'\nL_0011234C:\n'
                '    ps2::at1_surface_geometry_source::indexed_quad(c,c.r[17].w[0],false);\n'
                '    c.r[16].d[0]=ld64(c.r[29].w[0]);c.r[17].d[0]=ld64(c.r[29].w[0]+8);\n'
                '    c.r[31].d[0]=ld64(c.r[29].w[0]+16);set32(c.r[29],c.r[29].w[0]+32);\n'
                '    c.pc=c.r[31].w[0];return;\n'+retired(obsolete,{0x11234c}))
            new=new.replace('set32(c.r[15], ld32((c.r[16].w[0] + 48u)));','')
        else:
            new=(f'\nL_{lo:08X}:\n    ps2::at1_surface_geometry_source::draw(c,{str(strip).lower()});\n'
                 '    return;\n'+retired_labels(old,{lo},'throw std::runtime_error("Retired surface geometry continuation");',
                                                leading_newline=True))
        text=exact(text,old,new)
    return '#include "at1_surface_geometry_source.hpp"\n'+text
