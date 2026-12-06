"""Source-bound AOT adapter for native authored effects, before GIF emission.

Authenticates the supported retail asset constructors and the exact dispatch
and writer scopes. It does not look at frame numbers, draw lists or GS output.
HSE source owners retain their effect callbacks; HiP source owners prepare
persistent local meshes and materials and remove the replaced VU/GIF builders.
"""
from __future__ import annotations

import argparse
from hashlib import sha256
import json
import re
from pathlib import Path
import shutil
from struct import unpack

from instrument_effect_asset_units import SITES, authenticate_elf, body, instrument_unit
from instrument_widescreen_units import VISIBILITY_SITES, sprite_visibility_rejection
import instrument_glyph_cache_units as glyph_cache

HIP_SDK_UNIT = 'unit_008B.cpp'
# Every retail caller of these SDK writers belongs to the Micro/Shape source
# scopes replaced below. They used to construct VU1 code uploads, launches,
# vertex UNPACKs and nested matrix command lists. The native source owner
# publishes those inputs directly; no packet writer may survive as a second
# implementation. The final SDK retirement stage removes the unused transport
# allocator and the material/list helpers after their native owners compose.
RETIRED_VU1_WRITERS = {
    HIP_SDK_UNIT: (
        (0x32e770,0x32eb28,'b434e97db4289b8a1470a2783595af723f731c0967b97d35a6560ad48c322a3b'),
        (0x32ec00,0x32f710,'644707a3708630ad5c69dd9902bc22e6ca00f07b7cfd3be798c1d264dfa5107b'),
    ),
    # Unreferenced retail polygon uploader. Its active sibling at 0x157FC8
    # is the EE/VU0 source projector used by native HSE and remains intact.
    'unit_0015.cpp': (
        (0x157d28,0x157fc8,'7335817176a49f3638a92c1da12ab7c9ff427ddcf6252f3ccb8fcda92609eeb3'),
    ),
}
HIP_PREPARE_UNIT = 'unit_008D.cpp'
HIP_REBUILT_SHAPE_UNIT = 'unit_0014.cpp'
HIP_ORDERED_SHAPE = (
    (0x150a24, 0x151134, 'e1460329b65f6b42b1cb6cded0a5db1c7aba52b131781c946d74f7a1c31f4a3d',
     'admit_model_order'),
    (0x151134, 0x1511f0, '7a0b19439de4d8b3a44b7214670424c37bb266666d5414b4b9ef318a528a6635',
     'retire_model_order'),
    (0x1511f0, 0x15181c, '26fbf072cba5245e45e67844ba0886aba6360dccbb8d64cfa3c25d4cafc22649',
     None),
)
HIP_PREPARE_RANGE = (
    (0x337d08,0x337da0,'84a8e0da91cdfea07c43bd42f9a94679926b9bb231d9252b1c8c58e2e277b297',
     ((0x337d08,'begin'),(0x337d30,'allocated'),(0x337d40,'allocation_error'),
      (0x337d60,'part'),(0x337d68,'part_done'))),
)
HIP_SHAPE_UNIT = 'unit_008E.cpp'
HIP_SHAPE_RANGES = (
    (0x33b7d0,0x33b800,'3b6b07b99fae8e497a8b68746b2cb12869238dd7fe4531c7dd3e7248e297754a',
     ((0x33b7d0,'block'),(0x33b7d8,'next_block'))),
    (0x33b800,0x33b888,'70201aa326f1c5deeef830852b0103a30c6785efc74d538bf74faf248203480a',
     ((0x33b800,'section'),(0x33b810,'next_section'),(0x33b840,'section_mesh'))),
    (0x33b888,0x33b8d8,'ff38be3224d01133ccc1e26f666ca5b2d148c017256bc53602bccdf22175f8f1',
     ((0x33b888,'mesh'),(0x33b8b0,'next_mesh'))),
)

# HiP gameplay owners are kept separate from Shape and GS publication.
HIP_ATTACHMENT_UNIT = 'unit_0015.cpp'
HIP_JOINT_UNIT = 'unit_0013.cpp'
HIP_POSE_UNITS = {'unit_008F.cpp', HIP_REBUILT_SHAPE_UNIT, HIP_JOINT_UNIT}
# Three scene collection callers share the model layout but have independent
# source events for their stage, battle and inventory activation gates.
MODEL_EVENT_UNITS = {'unit_0073.cpp', 'unit_0088.cpp'}

SCOPES = {
    **{name: () for name in RETIRED_VU1_WRITERS},
    HIP_SHAPE_UNIT: (),
    HIP_PREPARE_UNIT: (),
    HIP_REBUILT_SHAPE_UNIT: (),
    HIP_JOINT_UNIT: (),
    'unit_008F.cpp': (),
    'unit_000B.cpp': (), # raw attached battle camera transform
    'unit_001D.cpp': (), # ordinary pooled HSE actor/descriptor lifecycle
    'unit_001E.cpp': (), # resident surface leaves
    **{name: () for name in MODEL_EVENT_UNITS},
    'unit_001F.cpp': (
        (0x17f244,0x17f24c,'dab810980ad223bdc886d125042cbe44f0d3c0e233819f05341e9820b91abba4'),
        (0x17f1a0,0x17f1a8,'0730db8a7c495e1765d5d21cde94788fa087eb2d83ba13352a6a5baf29985bf4'),
        (0x17f15c,0x17f1a0,'b195c9d54b9c7130b298aef3ee133919f01c985ec9fe5955b41f0fa2bf1a2067'),
        (0x17f1bc,0x17f21c,'dfea571d966c57625fcdbf49bb54f3f47006208f6d2e049d305425b52b0915f2'),
        (0x17f22c,0x17f23c,'e21d6e1fe24585b45bb7e1bcdde7a1aa0fea2da4732d874f22e219e87f17f9c8'),
    ),
    'unit_0018.cpp': (), # all native particle materials and both quad forms
    'unit_0009.cpp': (
        (0x126790,0x126abc,'bda0236474674d590f7e5a086b15211ced4061f95f57ca16814bdfd981027c6d'),
        (0x126abc,0x126edc,'c8b5dfe7acbcf1b760121d96b63689610124c230b7db771de338d0dff973aad4'),
        (0x127f08,0x127fc8,'12828b748070f657e24d5084f0ba225a6afb77fd95fd5baa07cdeca474f3d1c2'),
    ),
    'unit_000A.cpp': (
        (0x128210,0x1282c0,'e2c94e726bfcb21ed54b111e884a98d6e334501299e47608719d9cb678682f4c'),
        (0x1285c0,0x128670,'f0169c6cd915babcd8c139e6a3749c43d0c2f76210e03907e42744a8779312ac'),
    ),
}
MODE5_ABI = {
    'unit_001F.cpp': (
        (0x17ea7c,0x17f050,'ea87191a395b7ecdc1a7844acc4c24e862e5c7fb9c4eabc14c0b7a428204c1d4'),
        (0x17c000,0x17c35c,'0e7ab48818a8f5188fa4ec4940a599f648252425bd1aea5cdd7163de109835ce'),
    ),
    'unit_001E.cpp': (
        (0x17abd8,0x17b1dc,'872fadc01dd872a0bee63357f08afc5bc64db8b368b5e6c0731728d6ab6e9c08'),
        (0x17bb2c,0x17bf44,'adb10bfa06c416c275ac36f921dcabda688d61b004ec031f5bfeefcbc5026780'),
        (0x17b454,0x17b6cc,'c404328d012dcf3a5b4bdb2be4b3837a4890140b13954498a82f288441e2f1c7'),
        (0x17b6cc,0x17bb2c,'ed97d802ebf66b1240bc382c44fc1bbb1ff377a6ef50ca563b3057c1291c21a5'),
        (0x17b1dc,0x17b348,'1c66fe4e01bfb21cdbae49bd172472569882a6882cf9bb6360c7e1dfc5ada3e2'),
    ),
}
# These read-only author bodies determine the plain/layered call ABI and
# every source-side write retained after native admission. A matching call
# site alone cannot authorize retirement after a changed helper.
PLAIN_ABI = {
    'unit_001F.cpp': ((0x17e110,0x17e5f0,'d234c8947863c8a61dc67881adaf7323e6d5de849857892311806237e35b36fa'),),
    'unit_001E.cpp': ((0x1799b0,0x179ea0,'3b7299689779685dbb4f5c4faa74ff783a94a7ccdb19c418844c948878ca7185'),),
}
# Complete JP source scopes for the 20-slot 264-byte HSE effect pool.
# authenticate_elf binds the ELF; these hashes bind generated control flow.
HSE_MOTION_ABI = {
    'unit_0009.cpp': (
        (0x125c00,0x125d38,'bee5db6ad4ec96cff2ac2698ca5ed30ccc61514a9d7a054aa4b13be7749a94b7','actor_reset'),
        (0x125db4,0x125e80,'6d2bc90b2b5769833661b3973c3219979ce2a7b1dbe060d771a0d833cd18481b','actor_reset'),
    ),
    'unit_000A.cpp': (
        (0x12a508,0x12a528,'5ee93f756622ecd01823df153383bd0ff0f808eb0b23bea05314beacd9cbcb71','resource_reset'),
        (0x12a528,0x12a5d8,'038ce860ad43c528c08f42041b871969af1665febdca89ccbb195b73075cf320','resource_release'),
    ),
    'unit_001D.cpp': (
        (0x174dc8,0x174e80,'8ed1a85f79104d2816b86554fc5d549ca6b6a5cfdf9b138ef0ac85c32ebdb968','owner_retire'),
        (0x174fcc,0x174fd4,'c5d993f4ec527da4c70c3937f4f10bc7b37efad9180bea3668699ee3c3d962d2','pool_reset'),
        (0x175168,0x175250,'1101a24954d7d444243d7efe21d7d65b20683a792379a3b9b4ad77fa2cd24aa2','commit'),
        (0x175250,0x175274,'5186db4abe79228f51fb6adbf3dffc9100a11baccec96a284d875ed7a2b9447f','owner_retire'),
        (0x175304,0x17533c,'990c4d58f0a358fa4bafb066de312bad2f84a06dda7882f804b2e1fb717f2384','pool_reset'),
    ),
    'unit_001F.cpp': (
        (0x17c694,0x17c73c,'d3d775647d9c23f10fcdb0ac94a17c15a5dacacb665f61695ab402c38dbee265','effect_reset'),
        (0x17c73c,0x17c788,'336541741dfdab897edc34b53cb80a757f8c828673582faf8b0dcc50333aca47','effect_reset'),
        (0x17c788,0x17c7b8,'742c54a775bd2791ff1d3e3913a77e5721520a430b77174528066260e84c0ba5','effect_reset'),
    ),
}
SOURCE_HELPERS = {
    'unit_0090.cpp': ((0x341f68,0x341f90,'e9ce926a9773f0e8b1129de8af006178aacf51d2309ab6f4b04881bea620a395'),),
    'unit_00B2.cpp': ((0x3cae98,0x3cb018,'dcbacf097e97fb52f2211cbcd77d1ffaf64bb8d24fb1cff0ca69c394f7710914'),),
    'unit_00B3.cpp': (
        (0x3cdec0,0x3ce258,'53e469ff7d547146901c5ec12757b04c88f71a015aad0d8b3af454ed0ed15d03'),
        (0x3cf198,0x3cf2e8,'04a4c781a4ff9aba349f1a422048bcd23abd71ad8c9a86f0399c06310d0fb25b'),
        (0x3cfb08,0x3cfc00,'d2e97228b26c993a681e1d71769d418114ad0d39f9b4ac63bc84c8cc1753e28e'),
    ),
}
PARTICLE_ABI = (
    (0x1622bc,0x162878,'37f4c9f9d6aed9be71fbb271a0693ab5728c7706a3364f5682e15b49e92f0f22'),
    (0x1635e4,0x16369c,'792cbb0c937205ce6f9401b3dedfe9e74e6b9e42f3ac94bf1dc348aa74cdb011'),
)
PARTICLE_LIFECYCLE_ABI = (
    (0x161da8,0x161e5c,'8b2b13b9d3bf7c14b0ef4dfe1890b73c9b016ac41604a36f650cad31e65471b5'),
    (0x161e5c,0x161ec8,'ee98dddf99a1257394e8748370faa642e722b99d21ec20d85af4719a3d6d0600'),
    (0x161ec8,0x161f7c,'4156d1044a329f69410dd4c816208ff6e07ef697ad223647e3e8065f4e498a4c'),
    (0x162954,0x1631c4,'363484b546dcd702cb33d78dae825d7c61aa25decad7843fcb5edcd68bc9840d'),
    (0x1631c4,0x1635bc,'c67df7b12b3458bd7a5829f1b41d53189d9f66749fb589578e8cf1c3d60b4101'),
)
PARTICLE_SORTER_ABI = (
    (0x12ed1c,0x12f940,'793630a77241fc859081bca30931eb41a0c1b89bdf0caf684d38d58f8099b291'),
    (0x12f940,0x12f95c,'12a87214ecf5eafad4855b01186f7a086031319c9c86cc4d22346e53c1b3230b'),
)
PARTICLE_ELF_WORDS = {
    0x12f948:0x0c0588af, 0x163650:0x0c0588af,
    0x1625fc:0x0c043655, 0x162674:0x0c041a53,
    0x1626bc:0xddcf0020, 0x1626c0:0xfdaf0010, 0x1626e8:0x46000146,
    0x161e5c:0x3c0f0001, 0x161ec8:0x27bdffe0, 0x162b60:0xadee0000, 0x162b64:0xa680000a,
    0x1632a8:0xadcf0000, 0x163400:0xa60f000a, 0x163564:0xadd00000,
}
OWNER = '#include "at1_effect_graph_cut.hpp"\n'
INGRESS = '#include "at1_authored_effect_ingress.hpp"\n'
PARTICLE_INGRESS = '#include "at1_battle_particle_ingress.hpp"\n'
RESULT = 'at1-authored-effect-instrumentation.json'
FORMAT = 'at1-authored-effect-source-v1'
PRODUCTION = 'effect-families'
EFFECT_UNITS = {'unit_000B.cpp', 'unit_0018.cpp', 'unit_001E.cpp', 'unit_001F.cpp', 'unit_001D.cpp', 'unit_0009.cpp', 'unit_000A.cpp', *RETIRED_VU1_WRITERS, HIP_SHAPE_UNIT, HIP_PREPARE_UNIT, *HIP_POSE_UNITS, *MODEL_EVENT_UNITS}


def units_for(profile):
    if profile == PRODUCTION:
        return set(SITES) | EFFECT_UNITS | glyph_cache.UNITS
    raise ValueError('unknown authored effect slice: '+str(profile))


def digest(data):
    return sha256(data).hexdigest()


def exact(block, old, new):
    if block.count(old) != 1:
        raise ValueError('authored effect AOT writer drift: '+old.strip())
    return block.replace(old,new,1)


def known_optional(text, old, new=''):
    if text.count(old)>1:
        raise ValueError('HSE Shadow AOT body drift: duplicate predecessor edit')
    return text.replace(old,new,1)


def hse_motion_unit(name,text):
    for lo,hi,pin,event in HSE_MOTION_ABI.get(name,()):
        block=body(text,lo,hi)
        if digest(block.encode('ascii')) != pin:
            raise ValueError(f'authored HSE motion AOT body drift at {lo:#x}')
        if event=='commit':
            # 0x17523c is also the target of failure jumps. Publish only
            # immediately after the successful active-bit write.
            anchor='    st64((c.r[14].w[0] + 256u), c.r[15].d[0]);\n'
        else:
            anchor=f'\nL_{lo:08X}:\n'
        call=f'    ps2::at1_authored_effect_ingress::hse_motion(c, ps2::at1_authored_effect_ingress::HseMotionEvent::{event});\n'
        text=exact(text,block,exact(block,anchor,anchor+call))
    return text


def original_hse(block):
    # Only invert source instrumentation with a known producer/site. The
    # complete raw leaf and individual graph blocks are still authenticated.
    for offset, reg in ((64,14),(96,15)):
        line=f'    st32((c.r[12].w[0] + {offset}u), '
        value=f'c.r[{reg}].w[0]'
        block=known_optional(block,line+f'ps2::at1_widescreen::session().field_marker_x(c, {value}));\n',line+value+');\n')
    return block


def original_projected_hse(block):
    # Invert only the established read-only observations at their exact
    # source labels. Keep them in the emitted code and reject duplicates,
    # moved hooks, changed arguments or any other predecessor edits.
    label='\nL_00128728:\n'
    block=known_optional(block,label+'    ps2::at1_scene_capture::actor_scene::finish_part(c);\n',label)
    from instrument_scene_units import ACTOR_SCENE_HOOKS
    for pc,hook in ACTOR_SCENE_HOOKS.items():
        label=f'\nL_{pc:08X}:\n'
        block=known_optional(block,label+hook,label)
    for pc,_ in VISIBILITY_SITES:
        label=f'\nL_{pc:08X}:\n'
        if label not in block:
            continue
        if block.count(label)!=1:
            raise ValueError('authored projected-HSE AOT body drift: duplicate source label')
        prefix,_,tail=block.partition(label)
        site,next_label,rest=tail.partition('\nL_')
        # A known PC argument at another branch is still changed source.
        # Normalize only this label's basic block, leaving misplaced calls
        # visible to the full-author SHA check below.
        site=known_optional(site,sprite_visibility_rejection(pc),'const bool t = c.r[2].d[0] != 0ull;')
        block=prefix+label+site+next_label+rest
    return block


def authenticate_projected_hse(name, text):
    # The author crosses an AOT unit boundary. Bind the whole helper, not
    # merely the three tag stores. Known source observations and the
    # widescreen predicate preserve their hooks; original bytes still bind.
    if name == 'unit_0009.cpp':
        block=text[text.index('\nL_00127A0C:\n'):text.rindex('\n}\n\n}')+1]
        pin='3e89529a6d388cf86162deaeefe6efc73be56bb243bf3346a647b7ed6c8da60a'
    elif name == 'unit_000A.cpp':
        block=body(text,0x128000,0x1287d8)
        pin='a54d330419b98c1e575f7972a0767b1c034830ac739de44e8d860c640ab1501a'
        if digest(body(text,0x128f2c,0x12903c).encode('ascii'))!='abf751b04bfc9b8b3d1da51f0be1152c5d532352430bbe0d6adc8337d4743dc4':
            raise ValueError('authored projected-HSE AOT body drift: projector')
    else:
        return
    if digest(original_projected_hse(block).encode('ascii'))!=pin:
        raise ValueError('authored projected-HSE AOT body drift: '+name)


def replace_actor_projector(text):
    # A complete HSE part is one native operation. The original loop's entries
    # remain numbered in the generated switch, with no executable continuation.
    first, end = 0x128f2c, 0x12903c
    source = body(text,first,end)
    prefix, suffix = text.split(source)
    for pc in (0x128fc0,0x128fc8,0x129010,0x129034):
        if f'L_{pc:08X}' in prefix or f'L_{pc:08X}' in suffix:
            raise ValueError('new external actor projector continuation')
    target = ('\nL_00128F2C:\nL_00128F48:\nL_00128FF8:\n'
              '    throw std::runtime_error("Retired HSE projector instruction continuation");')
    return '#include "at1_actor_projection.hpp"\n'+prefix+target+suffix


BATTLE_BODY_RETURN = (
    "    ps2::at1_scene_capture::actor_scene::finish_actor(c);\n"
    "    ps2::at1_scene_capture::battle_body::finish(c);\n"
)


def battle_body_draw(name,shape):
    owner='ps2::at1_scene_capture::battle_body'
    accepted='[[clang::musttail]] return unit_000A(c, 26u, depth);' if name=='unit_0009.cpp' else 'goto L_00128728;'
    return f'    if ({owner}::draw(c, {owner}::Shape::{shape})) {{ {accepted} }}\n'


def instrument_battle_body(name, text):
    # Original image/palette callbacks have finished at both ingresses.
    # Publication goes straight to the same ordered native queue.
    if name == "unit_0009.cpp":
        arms = ((0x127ee0, "rectangle"),)
    elif name == "unit_000A.cpp":
        arms = ((0x1281e4, "strip"), (0x128598, "rotated_strip"))
        end = "\nL_00128740:\n"
        text = exact(text, end, end + BATTLE_BODY_RETURN)
    else:
        return text
    for at,shape in arms:
        label = f"\nL_{at:08X}:\n"
        text = exact(text,label,label+battle_body_draw(name,shape))
    return '#include "at1_scene_capture.hpp"\n'+text


def replace_hip_shape_owner(text,ranges,method,state,extra):
    namespace = 'ps2::at1_scene_lists::hip_shape'
    for lo,hi,pin,entries in ranges:
        source = body(text,lo,hi)
        if digest(source.encode('ascii')) != pin:
            raise ValueError(f'HiP Shape walker AOT body drift: {lo:08x}')
        labels = {row[:-1] for row in source.splitlines() if row.startswith('L_') and row.endswith(':')}
        entry_labels = {f'L_{pc:08X}' for pc,_ in entries}
        prefix,suffix = text.split(source)
        if any(label in prefix or label in suffix for label in labels-entry_labels):
            raise ValueError(f'new external HiP Shape continuation: {lo:08x}')
        target = ''.join(f'\nL_{pc:08X}:\n    {namespace}::{method}(c, {namespace}::{state}::{entry}{extra});\n    return;'
                         for pc,entry in entries)
        text = prefix+target+suffix
    return '#include "at1_scene_lists.hpp"\n'+text


def replace_hip_source_scope(text, lo, hi, pin, replacement, owner="HiP", fallthrough=False):
    """Retire the whole authenticated graphics owner, including its continuations."""
    import re
    start=text.index(f'\nL_{lo:08X}:\n')
    end=text.index(f'\nL_{hi:08X}:\n',start) if hi is not None else text.rindex('\n}\n\n}')
    original=text[start:end]
    if digest(original.encode('ascii'))!=pin:
        raise ValueError(f'{owner} source owner AOT body drift: {lo:08x}')
    labels=set(re.findall(r'^L_([0-9A-F]{8}):$',original,re.M))
    live=set(re.findall(r'^L_([0-9A-F]{8}):$',replacement,re.M))
    # The central dispatch retains original slot numbers, but replaced packet
    # continuations have no body and no legacy fallback. Any unexpected entry
    # is a source/continuation contract error, never a second graphics path.
    retired=labels-live
    aliases=''.join(f'\nL_{pc}:\n' for pc in sorted(retired))
    if aliases:
        aliases+=f'    throw std::runtime_error("Retired {owner} graphics continuation");\n'
    enter=f'\n    goto L_{lo:08X};\n' if fallthrough else ''
    return text[:start]+enter+aliases+replacement+text[end:]


def hip_pose_unit(name,text):
    if name==HIP_SHAPE_UNIT:
        changes=(
            (0x3387d0,0x338c18,'b48597f4a52d85389fff5e3ecffda4397dd20d8a2095e626b775fe4fc3ef821e',''),
            (0x338c18,0x338cf0,'4539f3873bfd8851540a68b8243c215096808a5e09ca9bf5780ebde7a3842e46',''),
            (0x338e14,0x338e44,'d25fa9d22f8e4cd3aaea0c2a2b1637bcae812688928deb6624cf4a415c5dadd8',
             '\nL_00338E14:\n'
             '    if (!ps2::hip_pose::update_hierarchy_node(c.r[17].w[0])) goto L_00338E50;\n'
             '    c.r[2].d[0]=0; goto L_00338E78;\n'),
            (0x338e90,0x3392c0,'025c54e49e5735555bf516f192841fba8728035a1d492ffa9b496901c822370d',''),
            (0x3394d8,0x339e90,'7ded25ea2b40565df6d47754aaff7cb08fc4fbcd53fbde876d9be33a45097ce9',''),
            (0x339f2c,0x339f84,'59ffcfc0ec08b17aa0076e86bc83ef113bcd9716406adef3ef0e053c730fe4ec',
             '\nL_00339F2C:\n'
             '    set32(c.r[17],ld32(c.r[18].w[0]+24));\n'
             '    if (!c.r[17].w[0]) goto L_00339F90;\n'
             '    set32(c.r[2],ps2::hip_pose::update_animation_node(\n'
             '        ps2::hip_pose::address(c.r[17].w[0]),ps2::hip_pose::ptr(c.r[18].w[0]+28)));\n'
             '    c.r[31].d[0]=ld64(c.r[29].w[0]+48);\n'
             '    if (c.r[2].d[0]) goto L_00339FF8;\n'
             '    goto L_00339FF0;\n'),
            (0x33b9d8,0x33b9e8,'3fb77be4f33f7dbc6de531c8a841eb40394b896d28804d3605f425a8c7e035be',''),
            (0x33bdf8,None,'1541892ababdc569da94c495abbb2f721adf2170e529d17599c9c8c056c785e7',''),
        )
    elif name==HIP_JOINT_UNIT:
        changes=(
            (0x14f7e0,0x14f924,'af096617d818322155b952655d85bbc4c04476e395f6b72e8cc0700ecf172331',
             '\nL_0014F7E0:\n    if(ps2::hip_pose::begin_model_camera(c))goto L_0014F924;\n'
             '    goto L_0014FA04;\n'),
            (0x14f99c,0x14fa04,'1614d2ec8b631026f84f91df6c331b0002b2d68c2e788cc4cca7a40bf56e9cd3',
             '\nL_0014F99C:\n    ps2::hip_pose::face_joint(c); goto L_0014FA04;\n'),
            (0x14fc78,0x14fca4,'06570f8c7d57e8d878dc6af0007ebabf5d88d95ad2759675ded23525f18b5da3',
             '\nL_0014FC78:\n    ps2::hip_pose::advance_joint(c); goto L_0014FCA4;\n'),
        )
    elif name=='unit_008F.cpp':
        def inverse_inputs(lo,hi,first):
            loads=''.join(f'    ld128((c.r[16].w[0]{offset}) & ~15u, c.vu0.vf[{first+i}]);\n'
                          for i,offset in enumerate(('', ' + 16u', ' + 32u', ' + 48u')))
            return exact(body(text,lo,hi),loads,f'    ps2::hip_pose::bind_blend_reference(c,{first});\n')

        reference=body(text,0x33c580,0x33c5c0)
        reference=exact(reference,'L_0033C580:\n','L_0033C580:\n    c.r[7].d[0]=c.r[4].d[0];\n')
        reference=exact(reference,'set32(c.r[2], c.r[4].w[0] + 16u);  c.pc = t;',
                        'c.r[2].d[0]=c.r[3].d[0];  c.pc = t;')
        changes=(
            (0x33c000,0x33c018,'bd1fbc4ca00136f5b28fae7113e65dd94725c3b10acff1cc2501d24bde0221ff',''),
            (0x33c244,0x33c260,'a759c6ea97a4624812d922d24ac347ac948bea763fdac5f1e60f79da10f2ec4f',
             '\nL_0033C244:\n'
             '    set32(c.r[16],ld32(c.r[17].w[0]+24));\n'
             '    if (!c.r[16].w[0]) goto L_0033C26C;\n'
             '    ps2::hip_pose::update_visibility(ps2::hip_pose::address(c.r[16].w[0]),c.fcr31);\n'
             '    ps2::hip_pose::store(c.r[17].w[0]+28,0u); goto L_0033C290;\n'),
            (0x33c31c,0x33c398,'a28a9aa6a8fe6824384793eb439786e528d21c142126d4bcb6a48098e5791c70',
             inverse_inputs(0x33c31c,0x33c398,6)),
            (0x33c3b4,0x33c478,'4e1a357182bf42cb8bdde2a16779a3a53d5b5de08d793868dcb775ec45a1b6a3',
             inverse_inputs(0x33c3b4,0x33c478,1)),
            (0x33c580,0x33c5c0,'9c18be1105b4c43620b38c9a774b22e6ba14ca7669c97db5a633176f1da46db5',reference),
            (0x33cc08,0x33cc34,'a2b78b1d6e768bc324a9ced6b8d71cd850701ef7145d56386866394e56dd629f',
             '\nL_0033CC08:\n'
             '    ps2::hip_pose::update_blend_matrix(ld32(c.r[29].w[0]+4),ld32(c.r[17].w[0]+16),\n'
             '        ld32(c.r[18].w[0]),ld32(c.r[29].w[0]));\n'
             '    set32(c.r[16],c.r[16].w[0]-1); set32(c.r[18],c.r[18].w[0]+4);\n'
             '    c.budget-=63; goto L_0033CC34;\n'),
        )
    else:
        restore='    c.r[16].d[0] = ld64'
        epilogue=restore+body(text,0x1546b4,0x1546f0).split(restore,1)[1]
        changes=(
            (0x1543a8,0x154400,'07f7ffee97b6f7b1c885e648d89f9e29c9e74b7e9a16d886c7b41182fde1e963',
             '\nL_001543A8:\n    if(ps2::hip_pose::query_attachment(c)) return;\n'
             +body(text,0x1543a8,0x154400).split('L_001543A8:\n',1)[1]),
            (0x154468,0x154648,'62e1ab362c6afc112576acf3be01d0a7796ece9556334b4cd171e699c18c311f',
             '\nL_00154468:\n    st32(c.r[29].w[0],c.r[2].w[0]); goto L_00154648;\n'),
            (0x1546b4,0x1546f0,'586edc78f71968d97f0f6e030d3e7f860f6578dff2fc5e356fda3bdb063f3823',
             '\nL_001546B4:\n    ps2::hip_pose::bind_attachment(c);\n'
             +epilogue),
        )
    for lo,hi,pin,code in changes:
        # Clip and joint lookups return sequentially. The Blend loop also
        # enters sequentially on its first row and through dispatch after a yield.
        live_fallthrough=lo in (0x14f7e0,0x14f99c,0x14fc78,0x154468,0x1546b4,0x33cc08)
        text=replace_hip_source_scope(text,lo,hi,pin,code,owner="HiP pose",fallthrough=live_fallthrough)
    return '#include "at1_hip_game_pose.hpp"\n'+text


def hip_source_unit(name,text):
    cut=lambda lo,hi,pin,code: replace_hip_source_scope(text,lo,hi,pin,code)
    if name==HIP_PREPARE_UNIT:
        changes=(
            (0x335ec8,0x335f60,'35ee1fb6c8fd2f144bf6ec55a0552c800972f521c70f8e969924b2c28c6cc080',
             '\nL_00335EC8:\n    (void)ps2::hip_scene::program_index(c.r[5].w[0]);\n'
             '    c.r[2].d[0]=c.r[5].d[0]; c.budget-=2; c.pc=c.r[31].w[0]; return;\n'),
            (0x335f60,0x335fb8,'c334a3ab49759fe45263e8be91499c2be0385970b9c515db497528d6ca706558',
             '\nL_00335F60:\n    ps2::hip_scene::source(c.r[4].w[0],832);\n'
             '    c.r[2].d[0]=c.r[4].d[0]; c.budget-=2; c.pc=c.r[31].w[0]; return;\n'),
            (0x336090,0x3360a0,'63929d91302f848c0178916b37cafb76884cd8eca631bda0328f386db62caaec',
             '\nL_00336090:\n    c.budget-=4;\n'),
            (0x336280,0x3362a4,'b77f67bc403e5ca7008ed58cc35ebd0313d82f63fb830da00f2d037e1130306b',
             '\nL_00336280:\n    st32(c.r[19].w[0]+24,c.r[17].w[0]);\n'
             '    st32(c.r[19].w[0]+28,0); c.budget-=2; goto L_0033640C;\n'),
            (0x336310,0x336378,'e92ab9cec2d91102a17024c09b2df40785908755799af228d242b3704a9dc13e',
             '\nL_00336310:\n    set32(c.r[17],ld32(c.r[19].w[0]+24));\n'
             '    if(!c.r[17].w[0]) goto L_00336384;\n'
             '    ps2::hip_scene::bind_micro(c.r[17].w[0]);\n'
             '    c.r[2].d[0]=0; c.budget-=8; goto L_00336410;\n'),
            (0x3363a4,0x3363e4,'ac4fcfb3a2ac4e8a81cb692eb97b2c2ac4128ee76dcc75898b02ca225d105e38',
             '\nL_003363A4:\n    set32(c.r[16],0x0fffffffu); goto L_003363E4;\n'),
            (0x3372c0,0x337bf8,'17f962eeee38e10b117896cf18a775099282c05d798ba05bd016a408a6c33b2a',''),
            (0x337bf8,0x337d08,'ab4cefb3736d5932be0d56bfeaf2897cf63ccd5ca4995206c4f8f0deac72ade3',
             '\nL_00337BF8:\n    ps2::hip_scene::author_part(c); return;\n'),
            (0x337da0,0x337f60,'959c6e60b3c0e2d680bd56047903505b11242baf9ed268294bbcf641c2403252',
             '\nL_00337DA0:\n    ps2::hip_scene::submission(c); return;\n'),
            (0x337f60,None,'c58fd6775ba7c3485e7caafcb4b2e3a795da39f82e33a1e451114e373de3ed77',
             '\nL_00337F60:\n    ps2::hip_scene::cached_prepare(c); return;\n'),
        )
    elif name==HIP_SHAPE_UNIT:
        changes=(
            (0x338000,0x338120,'2f2f7b2bb4659d14652f461e97ba9e85309ecf93aa00074586c8628edc1569d4',''),
            (0x338250,0x338298,'c8fee7a3e6cb4d421b655c0d379ac83cb01668f7b50e4ed5f8cd634b82a0a6b1',
             '\nL_00338250:\n    set32(c.r[2],ld32(c.r[18].w[0]));\n'
             '    set32(c.r[3],ld32(c.r[20].w[0]+52));\n'
             '    set32(c.r[17],c.r[3].w[0]+4*c.r[2].w[0]);\n'
             '    st32(c.r[17].w[0],c.r[19].w[0]); c.r[2].d[0]=0;\n'
             '    c.budget-=5; goto L_00338298;\n'),
            (0x3382f0,0x338378,'858ab370e9b7f349200a0187281059a0134d52abc71b09041a6129d2fd6feb7f',
             '\nL_003382F0:\n    c.r[2].d[0]=0; c.budget-=2; c.pc=c.r[31].w[0]; return;\n'),
            (0x3384dc,0x338514,'710489c61478486e89a53a499fb04f7cbe13df5dcf8b7f2001d9a7e7a6bdd7f0',
             '\nL_003384DC:\n    set32(c.r[17],ld32(c.r[18].w[0]+24));\n'
             '    if(!c.r[17].w[0]) goto L_00338530;\n'
             '    c.r[4].d[0]=c.r[17].d[0]; set32(c.r[31],0x338500);\n'
             '    if(depth<kMaxDepth) unit_008D(c,274u,depth+1u); else {c.pc=0x337da0;return;}\n'
             '    if(c.pc!=0x338500) return;\n'
             '\nL_00338500:\n    c.r[3].d[0]=c.r[2].d[0]; goto L_00338514;\n'),
            (0x338540,0x3385d0,'0e67e84ad696abb1ae18cfa40348614b24f2177f32c3c262c3408bb22b45f851',
             '\nL_00338540:\n    goto L_003385D0;\n'),
            (0x338688,0x3386d8,'b2dfa54eab689780b501937102f7cda6accf5b6382b504c3029976b9f771a97a',
             '\nL_00338688:\n    st32(c.r[4].w[0]+8,(c.r[2].w[0]&~1u)|(c.r[17].w[0]&1u));\n'
             '    c.r[2].d[0]=0; c.budget-=4; goto L_003386D8;\n'),
            (0x33871c,0x338764,'551df84d62128254ea4f9468160fe1e21ef4d9e778b2bd4aee49b2ef18efa7c4',
             '\nL_0033871C:\n    st32(c.r[16].w[0]+48,c.r[17].w[0]);\n'
             '    c.budget-=1; goto L_00338764;\n'),
        )
    else:
        return text
    for lo,hi,pin,replacement in changes:
        text=cut(lo,hi,pin,replacement)
    return '#include "at1_hip_scene.hpp"\n'+text


def model_lifetime_unit(name,text):
    models='ps2::at1_model_collection::'
    if name==HIP_JOINT_UNIT:
        spans=(
            (0x14efe4,0x14f0b4,'40362b556e67097c7b71ef16c2d1c128306af4b3e584017a1f7c53490c4ba29a',(
                ('\nL_0014EFE4:\n',1,f'\nL_0014EFE4:\n    (void){models}retire(c.r[4].w[0]);\n'),
                ('    st32((c.r[16].w[0] + 88u), 0u);\n',1,''),
                ('    st32((c.r[16].w[0] + 308u), c.r[15].w[0]);\n',1,''),
                ('    st32((c.r[16].w[0] + 44u), c.r[15].w[0]);\n',1,''),
                ('    st32((c.r[16].w[0] + 512u), 0u);\n',1,''),
                ('    st32((c.r[16].w[0] + 596u), 0u);\n',1,''),
            )),
            (0x14f0b4,0x14f14c,'09576a332ada1df5f9bb511deee04bd116debc9ce57291e8877e07fd3f9962c5',(
                ('    st32((c.r[17].w[0] + 88u), 0u);\n',1,''),
                ('    st32((c.r[17].w[0] + 308u), c.r[16].w[0]);\n',1,''),
                ('    st32((c.r[17].w[0] + 44u), c.r[16].w[0]);\n',1,''),
                ('    st32((c.r[17].w[0] + 512u), c.r[16].w[0]);\n',1,''),
                ('    st32((c.r[17].w[0] + 596u), c.r[16].w[0]);\n',1,''),
            )),
            (0x14f364,0x14f380,'c23c7004db5812175b7f54a348ec083312ab8357cbd1804e527faf6b898ecdac',(
                ('ld32((c.r[4].w[0] + 44u))',1,f'{models}program(c.r[4].w[0])'),
            )),
            (0x14f474,0x14f498,'d0c4f99e4e9edb2ac1709acc11c013af845667692d921aac83db4201090db66f',(
                ('    st32((c.r[19].w[0] + 308u), c.r[17].w[0]);\n'
                 '    st32((c.r[19].w[0] + 44u), c.r[17].w[0]);\n'
                 '    st32((c.r[19].w[0] + 88u), c.r[16].w[0]);\n',1,
                 f'    {models}publish(c.r[19].w[0],c.r[16].w[0],c.r[17].w[0]);\n'),
            )),
            (0x14fda8,0x14fdd4,'ff468f0a97f6f2ebbb65f8dd1f7ec4d98fa7caca932e38a43b26634124eb6250',(
                ('ld32((c.r[4].w[0] + 596u))',1,f'{models}retire(c.r[4].w[0])'),
            )),
        )
    elif name==HIP_REBUILT_SHAPE_UNIT:
        spans=((0x15354c,0x153618,'ba17c0617706885e522b0aa7e7b3a0554eb18449e85a776187df80ef5f01d0bd',(
            ('st32((c.r[4].w[0] + 2160u), 0u)',1,f'{models}enable(c.r[4].w[0]+1648,false)'),
            ('st32((c.r[4].w[0] + 2160u), c.r[15].w[0])',2,f'{models}enable(c.r[4].w[0]+1648,c.r[15].w[0]!=0)'),
            ('st32((c.r[4].w[0] + 1552u), 0u)',1,f'{models}enable(c.r[4].w[0]+1040,false)'),
            ('st32((c.r[4].w[0] + 1552u), c.r[15].w[0])',1,f'{models}enable(c.r[4].w[0]+1040,c.r[15].w[0]!=0)'),
        )),)
    elif name=='unit_0073.cpp':
        spans=((0x2ce280,0x2ce6b4,'7f4b78cc811266855b2b8206d5de0ee55513a49d362a17fed6f889a8a8db6579',(
            ('st32((c.r[4].w[0] + 2176u), 0u)',1,f'{models}enable(c.r[4].w[0]+1664,false)'),
            ('st32((c.r[4].w[0] + 2176u), c.r[15].w[0])',2,f'{models}enable(c.r[4].w[0]+1664,c.r[15].w[0]!=0)'),
            ('st32((c.r[4].w[0] + 1568u), 0u)',1,f'{models}enable(c.r[4].w[0]+1056,false)'),
            ('st32((c.r[18].w[0] + 1568u), c.r[15].w[0])',1,f'{models}enable(c.r[18].w[0]+1056,c.r[15].w[0]!=0)'),
            ('st32((c.r[15].w[0]), c.r[14].w[0])',3,f'{models}enable(c.r[15].w[0]-512,c.r[14].w[0]!=0)'),
            ('st32((c.r[16].w[0] + 1568u), c.r[2].w[0])',1,f'{models}enable(c.r[16].w[0]+1056,c.r[2].w[0]!=0)'),
        )),)
    elif name=='unit_0088.cpp':
        spans=((0x3203fc,0x320434,'3429192b03ac7c90d4dc41598f70387df0b85140d3c7345b88e96a8a912ff765',(
            ('st32((c.r[14].w[0] + 512u), c.r[15].w[0])',1,f'{models}enable(c.r[14].w[0],c.r[15].w[0]!=0)'),
        )),)
    else:
        spans=((0x3362d4,0x3362f8,'c6d8f6eb5d9676689c46f16859b286f2be1cb947eb499d2de5b02a9e3fd52d0d',(
            ('set32(c.r[2], ld32((c.r[2].w[0])))',1,f'set32(c.r[2], {models}micro_selection(c.r[2].w[0]))'),
        )),)
    for lo,hi,pin,edits in spans:
        original=body(text,lo,hi)
        if digest(original.encode('ascii'))!=pin:
            raise ValueError(f'native model lifecycle AOT body drift: {lo:08x}')
        updated=original
        for old,count,new in edits:
            if updated.count(old)!=count:
                raise ValueError(f'native model lifecycle writer drift: {lo:08x}')
            updated=updated.replace(old,new)
        text=text.replace(original,updated,1)
    return '#include "at1_model_collection.hpp"\n'+text


def model_appearance_unit(name,text):
    hip='ps2::hip_scene::'
    if name==HIP_JOINT_UNIT:
        spans=(
            (0x14f044,0x14f0b4,'d366a159297da0cb495ca288aaf4b639567c4da94a76cbfc705d0af42c221d1a',
                tuple((f'    st32((c.r[16].w[0] + {offset}u), {word});\n','')
                      for offset,word in ((544,'0u'),(548,'0u'),(552,'0u'),(556,'0u'),(568,'0u'),
                                          (576,'c.f[0]'),(580,'c.f[0]'),(584,'c.f[0]'),(588,'c.f[0]')))+(
                    ('    c.r[15].sd[0] = static_cast<std::int32_t>(0x00A70000u);\n'
                     '    set32(c.r[15], c.r[15].w[0] + 31392u);\n'
                     '    c.f[0] = ld32((c.r[15].w[0]));\n',''),
                    ('    set32(c.r[15], 0u - 1u);\n'
                     '    st32((c.r[16].w[0] + 572u), c.r[15].w[0]);\n',''),
                )),
            (0x14f310,0x14f364,'ead797b29455d628cb30361037713685c4ad590f880bb5b9b4842820c29353d7',
                (('    set32(c.r[15], ld32((c.r[16].w[0] + 20u)));\n'
                  '    c.r[14].sd[0] = static_cast<std::int32_t>(0x00A70000u);\n'
                  '    set32(c.r[14], c.r[14].w[0] + 31440u);\n'
                  '    c.f[0] = ld32((c.r[14].w[0]));\n'
                  '    st32((c.r[15].w[0] + 244u), c.f[0]);\n'
                  '    set32(c.r[15], ld32((c.r[16].w[0] + 20u)));\n'
                  '    c.r[14].sd[0] = static_cast<std::int32_t>(0x00A70000u);\n'
                  '    set32(c.r[14], c.r[14].w[0] + 31444u);\n'
                  '    c.f[0] = ld32((c.r[14].w[0]));\n'
                  '    st32((c.r[15].w[0] + 248u), c.f[0]);\n'
                  '    set32(c.r[15], ld32((c.r[16].w[0] + 20u)));\n'
                  '    st32((c.r[15].w[0] + 252u), c.f[0]);\n',
                  f'    {hip}bind_model_common(c.r[16].w[0], ld32(c.r[16].w[0]+20u));\n'),)),
        )
        text=replace_hip_source_scope(text,0x14fa04,0x14fb78,
            '63986e2b066588d3a433437f131f4954812cb74d2259d50b394c324c16fc2d3e',
            f'\nL_0014FA04:\n    set32(c.r[14],{hip}advance_model_appearance(c,c.r[17].w[0]));\n',
            owner='HiP appearance',fallthrough=True)
    elif name==HIP_REBUILT_SHAPE_UNIT:
        spans=(
            (0x153618,0x153648,'4942414d5113ef2cc50bd4227124b69450ab2e5fbe8521ae7e735dcff8e89720',(
                ('st32((c.r[4].w[0] + 2236u), c.f[1])',f'{hip}model_fade_alpha(c.r[4].w[0]+1648,c.f[1])'),
                ('    st32((c.r[15].w[0] + 1616u), c.f[1]);\n'
                 '    st32((c.r[15].w[0] + 1620u), c.f[1]);\n'
                 '    st32((c.r[15].w[0] + 1624u), c.f[1]);\n',
                 f'    {hip}model_fade_rgb(c.r[15].w[0]+1040,c.f[1]);\n'),
            )),
            (0x153b24,0x153b84,'e3209fe7afd0715bcf04df80acf8439c00e8582ea8950e69a17091eee95fb62a',(
                ('st32((c.r[13].w[0] + 552u), c.f[0])',f'{hip}model_uv_rate(c.r[13].w[0],0,c.f[0])',2),
            )),
            (0x153b84,0x153bd0,'96aea8e81c426aa9658030a98ab371c7a2996b9fe53269c92d60f4324556fe3e',(
                ('st32((c.r[14].w[0] + 556u), c.f[0])',f'{hip}model_uv_rate(c.r[14].w[0],1,c.f[0])',2),
            )),
            (0x153c30,0x153c98,'c673c09aee127990db8bb7d276fbd2193627e84e919555a763fc1cfc502f2daa',(
                ('    set32(c.r[14], c.r[14].w[0] + 576u);\n',''),
                ('    ld128((c.r[15].w[0]) & ~15u, c.vu0.vf[4]);\n'
                 '    set32(c.r[8], c.f[0]);\n'
                 '    c.vu0.vf[5] = c.r[8];\n'
                 '    vu::mulbc4<1>(c.vu0, 15u, 6u, 4u, c.vu0.vf[5].w[0]);\n'
                 '    st128((c.r[14].w[0]) & ~15u, c.vu0.vf[6]);\n',
                 f'    {hip}model_color(c.r[14].w[0],c.r[15].w[0],c.f[0]);\n'),
            )),
        )
    else:
        fade='    st32((c.r[15].w[0] + 1632u), c.f[3]);\n'
        repeats=''.join('    c.r[15].sd[0] = static_cast<std::int16_t>(ld16((c.r[14].w[0])));\n'
                        '    mmi::mult(c, 0, c.r[15].w[0], c.r[13].w[0]);\n'
                        '    c.r[15].d[0] = c.lo.d[0];\n'
                        '    set32(c.r[15], c.r[15].w[0] + c.r[18].w[0]);\n'
                        f'    st32((c.r[15].w[0] + {offset}u), c.f[3]);\n' for offset in (1636,1640))
        spans=(
            (0x2ce340,0x2ce470,'e83de6d2a3575c3b0b7d9621c8498029be5c72d1105c41b6cf6bb63e060453d0',(
                (fade+repeats,f'    {hip}model_fade_rgb(c.r[15].w[0]+1056,c.f[3]);\n'),
            )),
            (0x2ce598,0x2ce5b0,'f6687e0bc6fdba997475b4a00a2b631c3c156a3630f434c776b60f9862763e31',(
                ('st32((c.r[15].w[0] + 1644u), c.f[1])',f'{hip}model_fade_alpha(c.r[15].w[0]+1056,c.f[1])'),
            )),
            (0x2ceaac,0x2ceb90,'a7c6d214f039947763d5f123ed8e25736bdd4b515987f13286c9b7e41c686703',(
                ('st32((c.r[13].w[0] + 8u), c.f[0])',f'{hip}model_uv_rate(c.r[13].w[0]-544,0,c.f[0])',2),
                ('st32((c.r[13].w[0] + 12u), c.f[0])',f'{hip}model_uv_rate(c.r[13].w[0]-544,1,c.f[0])',2),
            )),
            (0x2ceb90,0x2cec0c,'15ce4ae2215661fc8ed4b29087d7c6cb900a1fef750f86b44cd5988ea4b75fbb',(
                ('    set32(c.r[15], c.r[15].w[0] + 1632u);\n',''),
                ('    ld128((c.r[13].w[0]) & ~15u, c.vu0.vf[4]);\n'
                 '    set32(c.r[8], c.f[0]);\n'
                 '    c.vu0.vf[5] = c.r[8];\n'
                 '    vu::mulbc4<1>(c.vu0, 15u, 6u, 4u, c.vu0.vf[5].w[0]);\n'
                 '    st128((c.r[15].w[0]) & ~15u, c.vu0.vf[6]);\n',
                 f'    {hip}model_color(c.r[15].w[0]+1056,c.r[13].w[0],c.f[0]);\n'),
            )),
        )
    for lo,hi,pin,edits in spans:
        original=body(text,lo,hi)
        if digest(original.encode('ascii'))!=pin:
            raise ValueError(f'HiP appearance source owner AOT body drift: {lo:08x}')
        updated=original
        for old,new,*counts in edits:
            if updated.count(old)!=(counts[0] if counts else 1):
                raise ValueError(f'HiP appearance source writer drift: {lo:08x}')
            updated=updated.replace(old,new)
        text=exact(text,original,updated)
    return '#include "at1_hip_scene.hpp"\n'+text


def model_bounds_unit(name,text):
    if name==HIP_JOINT_UNIT:
        body_14f018=body(text,0x14f018,0x14f040)
        flags='    st32((c.r[16].w[0] + 288u), 0u);'
        changes=(
            (0x14f018,0x14f040,'06f793c93b5f2f73d78fc4981e4b43b049582b7c701614bcdd7c4a7a938cfb8d',
             '\nL_0014F018:\n    c.budget-=63;\n'+flags+body_14f018.split(flags,1)[1]),
        )
    elif name==HIP_REBUILT_SHAPE_UNIT:
        start=body(text,0x150698,0x1506e8)
        for saved in range(16,24):
            start=exact(start,f'    st64((c.r[29].w[0] + {64+8*(saved-16)}u), c.r[{saved}].d[0]);\n','')
        start=exact(start,'    st64((c.r[29].w[0] + 128u), c.r[30].d[0]);\n','')
        start=exact(start,'    set32(c.r[12], c.r[4].w[0] + 144u);\n'
            '    st32((c.r[29].w[0] + 48u), c.r[12].w[0]);\n'
            '    st32((c.r[29].w[0] + 52u), 0u);\n','')
        background=exact(body(text,0x153c30,0x153c98),
            '    set32(c.r[14], c.r[21].w[0] << 2);\n'
            '    set32(c.r[14], c.r[14].w[0] + c.r[23].w[0]);\n'
            '    c.r[15].d[0] = 0ull | 63280ull;\n'
            '    set32(c.r[14], c.r[14].w[0] + c.r[15].w[0]);\n'
            '    set32(c.r[13], c.r[13].w[0] + c.r[18].w[0]);\n'
            '    set32(c.r[15], ld32((c.r[13].w[0] + 12u)));\n'
            '    c.r[15].d[0] = c.r[15].d[0] ^ 5ull;\n'
            '    c.r[15].d[0] = c.r[15].d[0] < static_cast<std::uint64_t>(1ll) ? 1ull : 0ull;\n'
            '    st32((c.r[14].w[0] + 4u), c.r[15].w[0]);\n','')
        changes=(
            (0x150698,0x1506e8,'ee5a10946184f32fd63e7fe02f75ae14baf4a22d627859bcf559b64675d4e2e6',start),
            (0x15071c,0x150948,'3f5d9e66133bdfb04207eac320794c2bd1bebdc6bc1153776b36108711fb5b7b',
             '\nL_0015071C:\n    ps2::hip_scene::finish_model_bounds(c); return;\n'),
            (0x152480,0x1525b0,'79732b0669b39b6a2545d257ac51773cf127ea746038bf7eb2274bfce9608aa6',
             '\nL_00152480:\n    ps2::hip_scene::expand_billboard_bounds(c); return;\n'),
            (0x153c30,0x153c98,'75d955024ed011e6a76bc9b4558b5ee8dc915a11629fb8533cba4f8147a4e8f8',background),
            (0x153cd8,0x153d9c,'aa3c6c5b969c89e65c3b429c10d6b139f6fa2a0de3656e7069dff60c8cec8ca4',
             '\nL_00153CD8:\n    ps2::hip_scene::field_camera_bounds(c); goto L_00153D9C;\n'),
            (0x153e34,0x153e64,'5316d4b4aad908fe0dd932477b3163a60a09fed7c803787209d90b23a37fcda0',''),
        )
    else:
        changes=((0x154180,0x154250,'4d46dc5e980e7cf49201f4343d52477ec930e89c14ea0d4195d09bbfa1b227e4',
            '\nL_00154180:\n    ps2::hip_scene::field_fog_bounds(c); goto L_00154250;\n'),)
    for lo,hi,pin,code in changes:
        text=replace_hip_source_scope(text,lo,hi,pin,code,owner='model bounds',fallthrough=lo==0x15071c)
    return '#include "at1_hip_scene.hpp"\n'+text


def particle_source_unit(text):
    for lo,hi,pin in (*PARTICLE_ABI,*PARTICLE_LIFECYCLE_ABI):
        if digest(body(text,lo,hi).encode('ascii'))!=pin:
            raise ValueError(f'particle source AOT body drift at {lo:#x}')
    text=replace_hip_source_scope(text,0x1623d0,0x1625c0,
        '437eb63d5b292303301f4fb481d6617ef4910ad3259bd8023b39cae44f26278b',
        '\nL_001623D0:\n    ps2::at1_battle_particle_ingress::prepare(c);\n    goto L_001625C0;\n', 'particle', True)
    text=replace_hip_source_scope(text,0x162660,0x162858,
        'd57b33b914f8bbd4cb8d373d4b279e0270393d2819df08646e663fb968e92db0',
        '\nL_00162660:\n    ps2::at1_battle_particle_ingress::complete(c);\n    goto L_00162858;\n'
        '\nL_0016267C:\n    ps2::at1_battle_particle_ingress::complete(c);\n    goto L_00162858;\n', 'particle', True)
    text=exact(text,'\nL_001625C0:\n    set32(c.r[8], c.f[0]);\n    c.vu0.vf[4] = c.r[8];\n'
        '    vu::div(c.vu0, c.vu0.vf[0].w[3], c.vu0.vf[4].w[0]);\n','\nL_001625C0:\n')
    first=text.index('\nL_001625C0:');last=text.index('\nL_00162660:',first)
    callbacks=text[first:last].replace('set32(c.r[15], ld32((c.r[16].w[0] + 48u)));','')
    text=text[:first]+callbacks+text[last:]
    for pc,hook in ((0x1622bc,'entry'),(0x161e5c,'clear_pool'),(0x161ec8,'clear_pool'),(0x163460,'retain_position')):
        anchor=f'\nL_{pc:08X}:\n'
        text=exact(text,anchor,anchor+f'    ps2::at1_battle_particle_ingress::{hook}(c);\n')
    for start,end,store,hook in (
        (0x162b24,0x162b88,'st32((c.r[15].w[0]), c.r[14].w[0]);','spawn'),
        (0x1633fc,0x163428,'st16((c.r[16].w[0] + 10u), static_cast<std::uint16_t>(c.r[15].w[0]));','advance'),
    ):
        block=body(text,start,end);anchor='    '+store+'\n'
        text=text.replace(block,exact(block,anchor,f'    ps2::at1_battle_particle_ingress::{hook}(c);\n'+anchor),1)
    return PARTICLE_INGRESS+text


def surface_source_unit(text):
    """All effect modes select explicit attachments, including mode 36/37."""
    from instrument_screen_font_units import retired
    wrappers=(
        (0x1799b0,0x179ea0,'3b7299689779685dbb4f5c4faa74ff783a94a7ccdb19c418844c948878ca7185',0x179b30,22,21,0x179e3c,0x179e68),
        (0x179ea0,0x17a418,'94492f1ada8a5b488e7091ddbb8cb2f52f278fd4c2510bea43f02d43cf81970f',0x179fc4,30,18,0x17a3b4,0x17a3e0),
        (0x17a990,0x17abd8,'e49fabcb0bff5f121d81dc44f33629a9fd4453fb1d63d2411ede1996ca680df5',0x17aa58,17,18,0x17ab88,0x17abb4),
        (0x17abd8,0x17b1dc,'872fadc01dd872a0bee63357f08afc5bc64db8b368b5e6c0731728d6ab6e9c08',0x17acf8,22,20,0x17b178,0x17b1a4),
    )
    def removed(block,keep=()):
        return retired(block,set(keep)).replace('Retired font graphics continuation','Retired effect surface continuation')
    for lo,hi,pin,clear,allocation,writer,end,done in wrappers:
        whole=body(text,lo,hi)
        if digest(whole.encode('ascii'))!=pin:
            raise ValueError(f'effect surface complete source drift at {lo:#x}')
        # The source actor, effect flags and coordinates stay in place. The
        # old VRAM allocator/retry and its DMA/free tail have no native role.
        first=whole.index('    c.r[15].sd[0] = static_cast<std::int16_t>(ld16((c.r[28].w[0] - 26614u)));')
        last=whole.index(f'\nL_{clear:08X}:\n',first)
        obsolete=whole[first:last]
        native=(f'    c.r[{allocation}].d[0]=0; c.r[4].d[0]=c.r[{writer}].d[0];\n'
                f'    goto L_{clear:08X};\n'+removed(obsolete))
        changed=whole[:first]+native+whole[last:]
        drain=(f'    {{ c.r[31].sd[0] = static_cast<std::int32_t>(0x{end:08X}u); '
               f'c.r[4].d[0] = c.r[{writer}].d[0] + 0ull;  '
               'if (depth < kMaxDepth) unit_0001(c, 259u, depth + 1u); '
               'else { c.pc = 0x0010694Cu; return; } '
               f'if (c.pc != 0x{end:08X}u) [[unlikely]] return; }}\n')
        changed=exact(changed,drain,f'    goto L_{end:08X};\n')
        obsolete=body(changed,end,done)
        changed=exact(changed,obsolete,
            f'\nL_{end:08X}:\n    goto L_{done:08X};\n'+removed(obsolete,{end}))
        text=exact(text,whole,changed)
    # No retail direct call, function pointer, or external continuation enters
    # the unused sibling author at 17A418. Remove its surface/DMA path too.
    text=replace_hip_source_scope(text,0x17a418,0x17a990,
        'd1bc8317ec5a088298cf6e6735e4d5a323b3a0918d9085565ffb235835b4ea90','',owner='unused effect surface')
    for lo,hi,pin,method in (
        (0x17b1dc,0x17b348,'1c66fe4e01bfb21cdbae49bd172472569882a6882cf9bb6360c7e1dfc5ada3e2','clear'),
        (0x17b348,0x17b454,'536baad95ace7ea089cd91ffa1e24594c8757b9c232f11ad3635e5c50af27bab','restore_display'),
    ):
        text=replace_hip_source_scope(text,lo,hi,pin,
            f'\nL_{lo:08X}:\n    ps2::at1_effect_surface_source::{method}(c); return;\n',owner='effect surface')
    for kind,pc in enumerate((0x17b454,0x17b6cc,0x17bb2c,0x17bf44)):
        anchor=f'\nL_{pc:08X}:\n'
        text=exact(text,anchor,anchor+f'    if (ps2::at1_effect_surface_source::begin(c,{kind})) return;\n')
    return '#include "at1_effect_surface_source.hpp"\n'+text


def ordered_shape_owner(text):
    for lo,hi,pin,method in HIP_ORDERED_SHAPE:
        replacement=f'\nL_{lo:08X}:\n    ps2::hip_scene::{method}(c); return;\n' if method else ''
        text=replace_hip_source_scope(text,lo,hi,pin,replacement,owner='HiP ordered Shape')
    text=replace_hip_source_scope(text,0x151c78,0x151c88,
        'ac569a47ed68f9b1fa9b2275fe84f0e4f91e57679d9abcf5935bb652b373011e',
        '\nL_00151C78:\n    ld128(c.r[29].w[0]&~15u,c.r[8]);\n'
        '    ps2::hip_scene::seed_shape_coefficients(c.r[16].w[0]&~15u,c.r[8]);\n'
        '    c.budget-=2;\n'
        '    { c.r[31].sd[0]=0x00151C88u; c.r[4].d[0]=0u;\n'
        '      if(depth<kMaxDepth) unit_0090(c,314u,depth+1u); else { c.pc=0x00343360u; return; }\n'
        '      if(c.pc!=0x00151C88u) return; }\n',owner='HiP coefficient seed')
    text=replace_hip_source_scope(text,0x152250,0x152480,
        'e11cc5c182be84f58c24eb5ad86923bd2f450c53f18444c3c201c70c6964056f',
        '\nL_00152250:\n    ps2::hip_scene::advance_model_uv(c); return;\n',owner='HiP material animation')
    return '#include "at1_hip_scene.hpp"\n'+text


def graph_unit(name, text, profile=PRODUCTION):
    if name == HIP_REBUILT_SHAPE_UNIT:
        return model_appearance_unit(name,model_bounds_unit(name,model_lifetime_unit(name,ordered_shape_owner(text))))
    if name == HIP_JOINT_UNIT:
        return model_appearance_unit(name,model_bounds_unit(name,model_lifetime_unit(name,hip_pose_unit(name,text))))
    if name == 'unit_008F.cpp':
        return hip_pose_unit(name,text)
    if name in MODEL_EVENT_UNITS:
        text=model_lifetime_unit(name,text)
        return model_appearance_unit(name,text) if name=='unit_0073.cpp' else text
    if name in RETIRED_VU1_WRITERS:
        for lo,hi,pin in RETIRED_VU1_WRITERS[name]:
            text=replace_hip_source_scope(text,lo,hi,pin,'',owner='VU1 packet')
        if name == HIP_ATTACHMENT_UNIT:
            text=model_bounds_unit(name,hip_pose_unit(name,text))
        return '#include <stdexcept>\n'+text
    if name == HIP_SHAPE_UNIT:
        return hip_pose_unit(name,hip_source_unit(name,replace_hip_shape_owner(text,HIP_SHAPE_RANGES,'locate','Entry','')))
    if name == HIP_PREPARE_UNIT:
        prepared = replace_hip_shape_owner(text,HIP_PREPARE_RANGE,
            'prepare<unit_008B,unit_008D>','Prepare',', depth')
        return model_lifetime_unit(name,hip_source_unit(name,prepared))
    if name in SOURCE_HELPERS:
        for lo,hi,pin in SOURCE_HELPERS[name]:
            if digest(body(text,lo,hi).encode('ascii'))!=pin:
                raise ValueError(f'authored projected-HSE helper AOT body drift at {lo:#x}')
        return text
    authenticate_projected_hse(name,text)
    if name=='unit_001E.cpp':
        # The horizontal leaf crosses the translator's unit boundary.
        start='\nL_0017BF44:\n'
        if text.count(start)!=1 or digest(text[text.index(start):].encode('ascii'))!='de2ff12fcc75feaf29c672d95902130e70030795f7424217aca08ba9b3c45b29':
            raise ValueError('authored surface AOT body drift at 0x17bf44')
    for lo,hi,pin in MODE5_ABI.get(name,()):
        if digest(body(text,lo,hi).encode('ascii'))!=pin:
            raise ValueError(f'authored mode-5 AOT body drift at {lo:#x}')
    for lo,hi,pin in PLAIN_ABI.get(name,()):
        if digest(body(text,lo,hi).encode('ascii'))!=pin:
            raise ValueError(f'authored plain-effect AOT body drift at {lo:#x}')
    if name=='unit_001D.cpp':
        return INGRESS+hse_motion_unit(name,text)
    if name=='unit_0018.cpp':
        return particle_source_unit(text)
    if name=='unit_000B.cpp':
        if digest(body(text,0x12cb38,0x12cc38).encode('ascii'))!='fe95b84c1924eb3c590838b7ce9c0cb1b457f5215d35d262a4e4e897aa2371aa':
            raise ValueError('particle attached camera source drift')
        anchor='\nL_0012CB38:\n'
        return PARTICLE_INGRESS+exact(text,anchor,anchor+'    ps2::at1_battle_particle_ingress::camera_model(c);\n')
    if name=='unit_0009.cpp':
        leaf=body(text,0x126328,0x126f18)
        if digest(original_hse(leaf).encode('ascii'))!='d4ccdd19ea85c170b190f0d2a28f918fce48bac791ea268303dd719cb7f24122':
            raise ValueError('HSE Shadow AOT body drift: writer')
    for lo, hi, pin in SCOPES[name]:
        block = body(text,lo,hi)
        original=original_hse(block) if name=='unit_0009.cpp' else block
        if name in ('unit_0009.cpp','unit_000A.cpp'):
            original=original_projected_hse(original)
        if digest(original.encode('ascii'))!=pin:
            raise ValueError(f'authored effect AOT body drift: {name}:{lo:08x}')
        if lo == 0x17f244:
            changed = exact(block,'if (depth < kMaxDepth) unit_001F(c, 160u, depth + 1u);',
                'if (depth < kMaxDepth) { ps2::at1_effect_graph_cut::Scoped effect_cut(c, '
                'ps2::at1_authored_effect_ingress::stage_wave(c), true); unit_001F(c, 160u, depth + 1u); '
                'if (c.pc == 0x0017F24Cu) ps2::at1_effect_graph_cut::finish(c); }')
        elif lo == 0x17f1a0:
            changed = exact(block,'if (depth < kMaxDepth) unit_001F(c, 169u, depth + 1u);',
                'if (depth < kMaxDepth) { ps2::at1_effect_graph_cut::Scoped effect_cut(c, '
                'ps2::at1_authored_effect_ingress::stage_mode5(c), true, ps2::at1_effect_graph_cut::Author::mode5); '
                'unit_001F(c, 169u, depth + 1u); '
                'if (c.pc == 0x0017F1A8u) ps2::at1_effect_graph_cut::finish(c, ps2::at1_effect_graph_cut::Author::mode5); }')
        elif lo in (0x17f15c,0x17f1bc,0x17f22c):
            layered=lo==0x17f22c
            author='layered' if layered else 'plain'
            unit,slot=('001F',150) if layered else ('001E',210)
            return_pc=0x17f234 if layered else 0x17f190 if lo==0x17f15c else 0x17f214
            changed=exact(block,f'if (depth < kMaxDepth) unit_{unit}(c, {slot}u, depth + 1u);',
                'if (depth < kMaxDepth) { ps2::at1_effect_graph_cut::Scoped effect_cut(c, '
                f'ps2::at1_authored_effect_ingress::stage_{author}(c), true, ps2::at1_effect_graph_cut::Author::{author}); '
                f'unit_{unit}(c, {slot}u, depth + 1u); '
                f'if (c.pc == 0x{return_pc:08X}u) ps2::at1_effect_graph_cut::finish(c, ps2::at1_effect_graph_cut::Author::{author}); }}')
            # Both recursive execution and return through the central AOT
            # dispatcher reach the same authenticated completion boundary.
            anchor=f'\nL_{return_pc:08X}:\n'
            changed=exact(changed,anchor,anchor+
                f'    ps2::at1_effect_graph_cut::finish(c, ps2::at1_effect_graph_cut::Author::{author});\n')
        elif lo in (0x15806c,0x15873c):
            changed=block  # admitted surface owners bypass both complete leaves
        elif lo in (0x127f08,0x128210,0x1285c0):
            changed=block  # the admitted source owner bypasses the complete writers

        elif lo == 0x33d8c8:
            changed=block  # resident clear owns the complete effect clear leaf
        else:
            changed=block  # native HSE source owner bypasses the complete leaf
        text=text.replace(block,changed,1)
    if name=='unit_001F.cpp':
        text=exact(text,'\nL_0017F24C:\n    c.budget -= 2;\n',
                   '\nL_0017F24C:\n    ps2::at1_effect_graph_cut::finish(c);\n    c.budget -= 2;\n')
        text=exact(text,'\nL_0017F1A8:\n    c.budget -= 2;\n',
                   '\nL_0017F1A8:\n    ps2::at1_effect_graph_cut::finish(c, ps2::at1_effect_graph_cut::Author::mode5);\n    c.budget -= 2;\n')
    if name=='unit_0009.cpp':
        from instrument_hse_screen_writers import transform as native_hse_screen
        text=native_hse_screen(text)
        for pc,statement in (
            (0x126328,'ps2::at1_effect_graph_cut::hse_entry(c);'),
            (0x1264d8,'if (ps2::at1_effect_graph_cut::hse_prepare(c)) goto L_001266D0;'),
            (0x126768,'if (ps2::at1_effect_graph_cut::hse_active(c)) { ps2::at1_effect_graph_cut::hse_complete(c); goto L_00126EA0; }'),
            (0x126784,'if (ps2::at1_effect_graph_cut::hse_active(c)) { ps2::at1_effect_graph_cut::hse_complete(c); goto L_00126EA0; }'),
            (0x127ca4,'if (ps2::at1_effect_graph_cut::projected_hse_prepare(c)) goto L_00127E40;'),
            (0x127ee0,'if (ps2::at1_effect_graph_cut::projected_hse_active(c)) { ps2::at1_effect_graph_cut::projected_hse_complete(c); [[clang::musttail]] return unit_000A(c, 26u, depth); }'),
            (0x127efc,'if (ps2::at1_effect_graph_cut::projected_hse_active(c)) { ps2::at1_effect_graph_cut::projected_hse_complete(c); [[clang::musttail]] return unit_000A(c, 26u, depth); }'),
        ):
            anchor=f'\nL_{pc:08X}:\n'
            text=exact(text,anchor,anchor+'    '+statement+'\n')
    if name=='unit_001E.cpp':
        text=surface_source_unit(text)
    if name=='unit_000A.cpp':
        text=replace_actor_projector(text)
    text=instrument_battle_body(name,text)
    from instrument_hse_timeline import transform as native_hse_timeline
    text=native_hse_timeline(name,hse_motion_unit(name,text))
    return OWNER+(INGRESS if name in HSE_MOTION_ABI else '')+text


def plan(source, elf, *, profile=PRODUCTION):
    raw = elf.read_bytes()
    image = authenticate_elf(raw)  # also binds every byte of the dispatch/writer ELF
    for pc, word in PARTICLE_ELF_WORDS.items():
        if unpack('<I',image.read(pc,4))[0] != word:
            raise ValueError(f'authored particle ELF word drift at {pc:#x}')
    sorter=source/'unit_000B.cpp'
    if sorter.is_symlink() or not sorter.is_file():
        raise ValueError('authored particle sorter AOT unit missing or symlinked')
    text=sorter.read_bytes().decode('ascii')
    for lo,hi,pin in PARTICLE_SORTER_ABI:
        if digest(body(text,lo,hi).encode('ascii'))!=pin:
            raise ValueError(f'authored particle sorter AOT body drift at {lo:#x}')
    # Authenticate the source authors and arithmetic helpers without
    # advertising unchanged files as transitions. The predecessor inventory
    # retains their complete content identities.
    for name in SOURCE_HELPERS:
        readonly=source/name
        if readonly.is_symlink() or not readonly.is_file():
            raise ValueError('authored effect AOT unit missing or symlinked: '+name)
        graph_unit(name,readonly.read_bytes().decode('ascii'),profile)
    files = {}
    for name in sorted(units_for(profile)):
        path=source/name
        if path.is_symlink() or not path.is_file():
            raise ValueError('authored effect AOT unit missing or symlinked: '+name)
        before=path.read_bytes()
        text=before.decode('ascii')
        after=graph_unit(name,text,profile) if name in SCOPES else instrument_unit(name,text,raw)
        after=glyph_cache.instrument_unit(name,after,raw).encode('ascii')
        files[name]=(before,after)
    return {'format':FORMAT,'slice':profile,'elf_sha256':digest(raw),
            'units':{n:{'before':digest(b),'after':digest(a)} for n,(b,a) in files.items()}},files


def apply(source, elf, output, expected, *, profile=PRODUCTION):
    receipt,files=plan(source,elf,profile=profile)
    if receipt!=expected:
        raise ValueError('authored effect AOT input binding drift')
    members=sorted(source.iterdir())
    if any(not m.is_file() or m.is_symlink() or m.name==RESULT for m in members):
        raise ValueError('invalid authored effect predecessor inventory')
    output.mkdir()
    for member in members:
        dst=output/member.name
        if member.name in files:
            dst.write_bytes(files[member.name][1])
        else:
            shutil.copy2(member,dst)
    (output/RESULT).write_text(json.dumps(receipt,indent=2)+'\n',encoding='utf-8')
    return receipt


def instrument(source, output, elf):
    binding,_=plan(source,elf)
    return apply(source,elf,output,binding)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode',choices=('snapshot','apply'))
    p.add_argument('--input',dest='source',required=True,type=Path)
    p.add_argument('--elf',required=True,type=Path)
    p.add_argument('--binding',required=True,type=Path)
    p.add_argument('--output',type=Path)
    a=p.parse_args()
    profile=PRODUCTION
    if a.mode=='snapshot':
        binding,_=plan(a.source,a.elf,profile=profile)
        with a.binding.open('x',encoding='utf-8') as stream:
            json.dump(binding,stream,indent=2)
            stream.write('\n')
    elif a.output is None:
        p.error('apply requires --output')
    else:
        apply(a.source,a.elf,a.output,json.loads(a.binding.read_text(encoding='utf-8')),profile=profile)


if __name__=='__main__':
    main()
