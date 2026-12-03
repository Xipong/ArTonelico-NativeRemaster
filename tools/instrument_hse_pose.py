"""Transfer the complete projected HSE part loop after its material owners bind."""
from hashlib import sha256

from instrument_authored_effect_units import original_projected_hse
from instrument_screen_font_units import exact, retired


def label(pc):
    return f'\nL_{pc:08X}:\n'


def scope(text, first, last):
    start=text.index(label(first))
    return text[start:text.index(label(last),start)]


def authenticate(source,witness):
    if sha256(original_projected_hse(source).encode('ascii')).hexdigest()!=witness:
        raise ValueError('HSE pose source body drift')


def dead(source,live):
    return retired(source, live).replace('Retired font graphics continuation','Retired HSE part continuation')


def instrument_unit(name,text):
    actor='ps2::at1_actor_projection'
    if name=='unit_0009.cpp':
        select=scope(text,0x127c0c,0x127ca4)
        authenticate(select,'f8deb7e1436f66b971e2fba58045105288a8b7d57e19c2a6407699dff4a6d362')
        text=exact(text,select,label(0x127c0c)+f'    if (!{actor}::select_pose(c)) {{\n'
                   '        [[clang::musttail]] return unit_000A(c, 27u, depth);\n    }\n')
        original=scope(text,0x127ca4,0x127e40)
        bind='    set32(c.r[15], ld32((c.r[19].w[0] + 20u)));'
        index=original.index(bind)
        prefix,math=original[:index],original[index:]
        authenticate(label(0x127ca4)+math,'0c2a5974efc80deaa432216704c07cd7f2b386cb4c92ba06cbccc7eb410c9f6e')
        body=(prefix+'    {\n'
              f'        const auto projected={actor}::project_source_part(c);\n'
              '        if (projected==0x127e40u) goto L_00127E40;\n'
              '        if (projected==0x128144u) { [[clang::musttail]] return unit_000A(c, 7u, depth); }\n'
              '        if (projected==0x1284f8u) {\n'
              '            if (c.budget<0 && preempt(c)) { c.pc=projected|kUnwind; return; }\n'
              '            [[clang::musttail]] return unit_000A(c, 20u, depth);\n'
              '        }\n'
              '        [[clang::musttail]] return unit_000A(c, 25u, depth);\n'
              '    }\n')
        text=exact(text,original,body+dead(original,{0x127ca4}))
        start=text.index(label(0x127e40))
        return text[:start]+text[start:].replace('ld32((c.r[29].w[0] + 208u))',f'{actor}::ordinal(c)')
    if name!='unit_000A.cpp':
        return text

    for lo,hi,pin in (
            (0x128080,0x128144,'23bda48ea827efbded29469380019b6144ef1b6316604be7c2ce1bb1c85ac831'),
            (0x12832c,0x1284f8,'a96b8c41fa945fb284df2c195f43b3cf476d766d1b115ed676f04835aa08fb6f')):
        old=scope(text,lo,hi)
        authenticate(old,pin)
        text=exact(text,old,dead(old,set()))
    old=scope(text,0x128724,0x128740)
    # The primitive cut previously retired its enclosing writer. The missing
    # image edge is part of the HSE loop, so reclaim its continuation here.
    witness=old.replace(label(0x128724)+'    throw std::runtime_error("Retired primitive graphics continuation");\n',
                        label(0x128724)+'    set32(c.r[14], ld32((c.r[29].w[0] + 208u)));\n    c.budget -= 1;')
    authenticate(witness,'d1d262e46c8fa17386a19820851ce4f5b7c8a0321f2567a3fb561b932e6d85b2')
    text=exact(text,old,label(0x128724)+'    c.budget -= 1;\n'+label(0x128728)+
               '    ps2::at1_scene_capture::actor_scene::finish_part(c);\n'+
               f'    if ({actor}::advance_pose(c)) {{\n'
               '        if (c.budget < 0 && preempt(c)) { c.pc=0x127ca4u|kUnwind; return; }\n'
               '        [[clang::musttail]] return unit_0009(c, 205u, depth);\n    }\n')
    start=text.index(label(0x128000))
    end=text.index(label(0x1287d8),start)
    text=text[:start]+text[start:end].replace('ld32((c.r[29].w[0] + 208u))',f'{actor}::ordinal(c)')+text[end:]
    return text
