"""Transfer the complete projected HSE part loop after its material owners bind."""
from hashlib import sha256

from aot_stage import replace_once as exact, retired_labels


def label(pc):
    return f'\nL_{pc:08X}:\n'


def scope(text, first, last):
    start=text.index(label(first))
    return text[start:text.index(label(last),start)]




def dead(source,live):
    return retired_labels(source, live, 'throw std::runtime_error("Retired HSE part continuation");', leading_newline=True)


def instrument_unit(name,text):
    actor='ps2::at1_actor_projection'
    if name=='unit_0009.cpp':
        select=scope(text,0x127c0c,0x127ca4)
        text=exact(text,select,label(0x127c0c)+f'    if (!{actor}::select_pose(c)) {{\n'
                   '        [[clang::musttail]] return unit_000A(c, 27u, depth);\n    }\n')
        original=scope(text,0x127ca4,0x127e40)
        bind='    set32(c.r[15], ld32((c.r[19].w[0] + 20u)));'
        index=original.index(bind)
        prefix,math=original[:index],original[index:]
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
        text=exact(text,old,dead(old,set()))
    old=scope(text,0x128724,0x128740)
    # The primitive cut previously retired its enclosing writer. The missing
    # image edge is part of the HSE loop, so reclaim its continuation here.
    witness=old.replace(label(0x128724)+'    throw std::runtime_error("Retired primitive graphics continuation");\n',
                        label(0x128724)+'    set32(c.r[14], ld32((c.r[29].w[0] + 208u)));\n    c.budget -= 1;')
    text=exact(text,old,label(0x128724)+'    c.budget -= 1;\n'+label(0x128728)+
               '    ps2::at1_scene_capture::actor_scene::finish_part(c);\n'+
               f'    if ({actor}::advance_pose(c)) {{\n'
               '        if (c.budget < 0 && preempt(c)) { c.pc=0x127ca4u|kUnwind; return; }\n'
               '        [[clang::musttail]] return unit_0009(c, 205u, depth);\n    }\n')
    start=text.index(label(0x128000))
    end=text.index(label(0x1287d8),start)
    text=text[:start]+text[start:end].replace('ld32((c.r[29].w[0] + 208u))',f'{actor}::ordinal(c)')+text[end:]
    return text
