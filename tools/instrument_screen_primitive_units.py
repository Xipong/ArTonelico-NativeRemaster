"""Retire the remaining source primitive outputs after native observers bind.

Projection, clipping, resource callbacks and native scene ownership retain their
original order. Complete authored values replace the former output storage.
"""
from hashlib import sha256
import re

from instrument_effect_asset_units import body
from instrument_screen_font_units import exact, retired
from resource_profile import load_profile, validate_elf

UNITS={'unit_0003.cpp','unit_0004.cpp','unit_0009.cpp','unit_000A.cpp','unit_000B.cpp'}
SOURCES={
    'unit_0003.cpp':(
        (0x10f0e8,0x10f374,'b8e0daad21cc3d5a78f130fe33501c2379d98bdd00faec9df87e4536f99fd637','ce5455c72499f9e8f13e9b4c16a45995935c60af39ff2c96a6d5c0c3d3ffd147'),
        (0x10f374,0x10f4f8,'837decab966953a222f59c6d1e1e23d153d18223e5a38f6a43316323ab0dc9c3','97038ceb9bf55f4bd28453f323fb46d7a2301f569147427b7273833d6db73573'),
        (0x10f4f8,0x10f6a4,'1f54f6d2452b805a744b89976d976f3bdb7eabaed18aebd051078abd16621d80','519219a3811aaab3f83ac6f8200e8240f96990c84ab7618af491caaa6bf92d33'),
        (0x10f7e0,0x10fa88,'55cf642becf98a944dba32b96b5b01ea45f6bbdcfd755d0d8194cbe6bdca90ad','762f01c39f70a45a2c74fc9f4ee3362326165bd2bf28513ca7cc1540dd27bbab'),
        (0x10fa88,0x10fd8c,'919f9ffc002115202bb136fbf3c8aba99fce7a1d9212396cb89df113ce466d86','d1acbfb1215beba5017c65f31e96c967e5f57bda89709c6633278608fc98b0dc'),
        (0x10fd8c,0x110000,'469682cee196f7a6c0cc59002e2498ae0f9b1f3361bbd07ed843defc03de8b32','868a228ee3d15d746b0e400a141e96b039475464a94cb3291a7d2da84652e301'),
    ),
    'unit_0004.cpp':(
        (0x110000,0x110080,'3a127b5ad334174ce0bb73274f2d6c89bd774389dde0241a4e6549b936390cb2','ee7beb6edba076537507de8bfeac1a3e09d63135f5cee5377910056962877303'),
        (0x1120b8,0x1122a8,'9a4216d674417a5c067d58b91d81d8617f8c62e889177be216b9ba36e3b60c54','c67ce7e824f4eac7a63106be4dd5ed31012e8767321fd1c546127cda997fadcf'),
    ),
    'unit_000B.cpp':((0x12cd90,0x12d158,'b72195c2523e706744d4bbe958ca550c2232d97d8a33077859878d1ea157daad','e723601d638bc776e8e955f218a8637f1822e1645a47675419df5849c476d10c'),),
    'unit_0009.cpp':((0x127a88,0x128000,'d9cc844c2f98ea84a7998df2cb39c34ed7b087ce3e18152b8a4d08f12fee6d8e','ac8c46b7886c832667b94b66f855803ee1fa7b0c4bf2318344ae5ab536459f4e'),),
    'unit_000A.cpp':((0x128000,0x1287d8,'feaf570485c273297a4094d0c6c1a54a4d70282091295cc43efa075143919695','a54d330419b98c1e575f7972a0767b1c034830ac739de44e8d860c640ab1501a'),),
}


def interval(text,lo,hi):
    if hi in (0x110000,0x128000):
        return text[text.index(f'\nL_{lo:08X}:\n'):text.rindex('\n}\n\n}')+1]
    return body(text,lo,hi)


def native_hooks(name):
    """The native source owners already installed by the preceding stages."""
    result={}
    if name=='unit_0009.cpp':
        from instrument_scene_units import ACTOR_SCENE_HOOKS
        for pc,hook in ACTOR_SCENE_HOOKS.items():result.setdefault(pc,[]).append(hook)
        for pc,statement in (
            (0x127abc,'ps2::at1_effect_graph_cut::projected_hse_entry(c);'),
            (0x127ca4,'if (ps2::at1_effect_graph_cut::projected_hse_prepare(c)) goto L_00127E40;'),
            (0x127ee0,'if (ps2::at1_effect_graph_cut::projected_hse_active(c)) { ps2::at1_effect_graph_cut::projected_hse_complete(c); [[clang::musttail]] return unit_000A(c, 26u, depth); }'),
            (0x127efc,'if (ps2::at1_effect_graph_cut::projected_hse_active(c)) { ps2::at1_effect_graph_cut::projected_hse_complete(c); [[clang::musttail]] return unit_000A(c, 26u, depth); }'),
        ):result.setdefault(pc,[]).append('    '+statement+'\n')
        arms=((0x127ee0,0x127efc,'rectangle'),)
        accepted='[[clang::musttail]] return unit_000A(c, 26u, depth);'
    else:
        from instrument_authored_effect_units import ACTOR_PROJECTION_RELEASE, BATTLE_BODY_FINISH
        result.setdefault(0x128728,[]).append(ACTOR_PROJECTION_RELEASE)
        result.setdefault(0x128740,[]).append(BATTLE_BODY_FINISH)
        arms=((0x1281e4,0x128200,'strip'),(0x128598,0x1285b4,'rotated_strip'))
        accepted='goto L_00128728;'
    owner='ps2::at1_scene_capture::battle_body'
    for at,resume,shape in arms:
        result.setdefault(at,[]).append(
            f'    if ({owner}::prepare(c, {owner}::Shape::{shape})) {{\n'
            f'        if ({owner}::submit(c)) {{ {accepted} }}\n'
            '    }\n')
        result.setdefault(resume,[]).append(f'    if ({owner}::submit(c)) {{ {accepted} }}\n')
    return result


def original(name,block):
    if name=='unit_000B.cpp':
        block=block.replace('    ps2::at1_glyph_cache::stage_record(c.r[13].w[0], c.r[19].w[0], c.r[15].d[0]);\n','')
    if name in ('unit_0009.cpp','unit_000A.cpp'):
        from instrument_authored_effect_units import known_optional,original_projected_hse
        for pc,hooks in native_hooks(name).items():
            label=f'\nL_{pc:08X}:\n'
            # Each later stage prepends at the same source label. Remove only
            # that exact prefix; submit also occurs inside another owner block.
            for hook in reversed(hooks):block=known_optional(block,label+hook,label)
        block=original_projected_hse(block)
    return block


def authenticate(name,text,elf):
    image=validate_elf(elf,load_profile())
    for lo,hi,elf_pin,aot_pin in SOURCES[name]:
        if sha256(image.read(lo,hi-lo)).hexdigest()!=elf_pin:
            raise ValueError(f'native primitive complete ELF drift: {lo:#x}')
        if sha256(original(name,interval(text,lo,hi)).encode('ascii')).hexdigest()!=aot_pin:
            raise ValueError(f'native primitive complete AOT drift: {lo:#x}')


def keep_prefix(block,first):
    # Keep the native source ownership hooks before the old allocation.
    return block[:block.index(first)]


def retire(old,keep):
    return retired(old,keep).replace('Retired font graphics continuation','Retired primitive graphics continuation')


def instrument_unit(name,text,elf):
    if name not in UNITS:return text
    authenticate(name,text,elf)
    if name=='unit_0003.cpp':
        for lo,hi,method in ((0x10f0e8,0x10f374,'border'),(0x10f4f8,0x10f6a4,'strip')):
            old=body(text,lo,hi)
            new=f'\nL_{lo:08X}:\n    ps2::at1_primitive_source::{method}(c);\n    return;\n'
            text=exact(text,old,new+retire(old,{lo}))
        # These retail routines have no direct callers or function pointers.
        # Remove their output implementation with the live source cutover.
        for lo,hi in ((0x10f374,0x10f4f8),(0x10f7e0,0x10fa88),
                      (0x10fa88,0x10fd8c),(0x10fd8c,0x110000)):
            old=interval(text,lo,hi)
            text=exact(text,old,retire(old,set()))
    elif name=='unit_0004.cpp':
        old=body(text,0x110000,0x110080)
        text=exact(text,old,retire(old,set()))
        whole=body(text,0x1120b8,0x1122a8)
        changed=whole
        lo=changed.index('    c.r[15].sd[0] = static_cast<std::int32_t>(0x00950000u);')
        hi=changed.index('    set32(c.r[14], ld32((c.r[5].w[0] + 144u)));',lo)
        changed=changed[:lo]+changed[hi:]
        old=changed[changed.index('\nL_001121A4:'):]
        tail=old[old.index('    c.r[16].d[0] = ld64((c.r[29].w[0] + 16u));'):]
        new='\nL_001121A4:\n    ps2::at1_primitive_source::stq(c);\n'+tail
        changed=exact(changed,old,new+retire(old,{0x1121a4}))
        changed=changed.replace('set32(c.r[15], ld32((c.r[16].w[0] + 48u)));','')
        text=exact(text,whole,changed)
    elif name=='unit_000B.cpp':
        whole=body(text,0x12cd90,0x12d158)
        old=body(whole,0x12cf58,0x12d0ac)
        new='\nL_0012CF58:\n    ps2::at1_primitive_source::fog_strip(c);\n    goto L_0012D134;\n'
        changed=exact(whole,old,new+retire(old,{0x12cf58}))
        changed=changed.replace('set32(c.r[15], ld32((c.r[17].w[0] + 48u)));','')
        text=exact(text,whole,changed)
    elif name=='unit_0009.cpp':
        old=interval(text,0x127ee0,0x128000)
        prefix=keep_prefix(old,'    set32(c.r[15], c.r[15].w[0] + 7u);')
        resume=keep_prefix(old[old.index('\nL_00127EFC:'):],'    set32(c.r[15], 0u + 7u);')
        emit=('    ps2::at1_primitive_source::projected_hse(c,ps2::at1_primitive_source::HseShape::rectangle);\n'
              '    [[clang::musttail]] return unit_000A(c, 26u, depth);\n')
        text=exact(text,old,prefix+emit+resume+emit+retire(old,{0x127ee0,0x127efc}))
        text=text.replace('set32(c.r[15], ld32((c.r[16].w[0] + 48u)));  goto L_00127EE0;','goto L_00127EE0;')
        # The sole remaining preload belongs to this part's old allocation.
        text=text.replace('L_00127EDC:\n    set32(c.r[15], ld32((c.r[16].w[0] + 48u)));','L_00127EDC:')
    else:
        old=body(text,0x128000,0x128080)
        text=exact(text,old,retire(old,set()))
        for lo,resume,hi,shape in ((0x1281e4,0x128200,0x12832c,'strip'),(0x128598,0x1285b4,0x128728,'rotated_strip')):
            old=body(text,lo,hi)
            prefix=keep_prefix(old,'    set32(c.r[15], c.r[15].w[0] + 11u);')
            resumed=keep_prefix(old[old.index(f'\nL_{resume:08X}:'):],'    set32(c.r[15], 0u + 11u);')
            emit=(f'    ps2::at1_primitive_source::projected_hse(c,ps2::at1_primitive_source::HseShape::{shape});\n'
                  '    goto L_00128728;\n')
            text=exact(text,old,prefix+emit+resumed+emit+retire(old,{lo,resume}))
        # Their material loaders still run; the old transport counter is gone.
        lo=text.index('\nL_00128000:');hi=text.index('\nL_001287D8:')
        source=text[lo:hi].replace('set32(c.r[15], ld32((c.r[16].w[0] + 48u)));','')
        text=text[:lo]+source+text[hi:]
    return '#include "at1_primitive_source.hpp"\n'+text
