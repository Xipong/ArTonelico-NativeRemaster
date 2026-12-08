"""Source-bound scene registry, actor capture and sprite AOT modules.

The resource transform composes these modules. Field membership handlers
replace the owned actor table, while the remaining source callbacks keep
their original ordered continuations.
"""
import hashlib
import re


def sha(data):
    return hashlib.sha256(data).hexdigest()


# Source camera pose is captured from the original temporary camera-world
# matrix after all field simulation/shake and the view publication complete.
FIELD_CAMERA_OWNER = 'unit_0028.cpp'
LOOK_AT_CAMERA_OWNER = 'unit_0090.cpp'
FIELD_CAMERA_SPANS = (
    ('unit_0028.cpp',0x1a1b4c,0x1a35b0,
     '46fb54bc06e0b6aada16ce80680e74662634deb4665762816fad691eca6f8cdd',
     '288815eaf7e2e30a31ad697f7de7d9bc64cb2d9686cb3ec8b677e1774c515cfb'),
    ('unit_0090.cpp',0x341cb8,0x341d88,
     '08155f4d8518258fc4a3107aa29630e4e499438cccdd18d9fcbcecb846b4b6e1',
     'c25e66cec4a6154a1de133e32d4ed8b2f10bc6c48f93bb4a69aa612fa006a487'),
    ('unit_0090.cpp',0x341d88,0x341e60,
     '9477846aa81b16996d90931577739cec23c35318dbb13ef021fdf490c2a147d1',
     '8a33a2d591a2823c8594539d3dbe8642215cc17fe83d7be655900b89608ffe5b'),
    ('unit_0090.cpp',0x342278,0x342328,
     'b259c743db25e0366fd2b671429e01d249e32932116b0f726431d07c67105515',
     '0b15fc21a21ae3972cbca3094caf06810f079332d531d22792ebf755e71096fa'),
    ('unit_000B.cpp',0x12c9b8,0x12ca6c,
     '07fe7b18802cda406b6e08c2441aa6d8277f5593f5108694384d39daa45009e6',
     '426a0c1a0e8d1e885d362284a7151b1a8452eeaacd0a165b01bfc509fea44413'),
)
FIELD_CAMERA_HOOKS = (
    (0x1a1fa8,250,'publish(c,c.r[18].w[0]-80u,c.r[30].w[0],c.r[29].w[0]+32u,ps2::field_camera::CameraWrite::cut)'),
    (0x1a271c,269,'publish(c,c.r[18].w[0]-80u,c.r[21].w[0],c.r[29].w[0]+48u)'),
    (0x1a2c98,284,'publish(c,c.r[18].w[0]-80u,c.r[21].w[0],c.r[29].w[0]+32u,ps2::field_camera::CameraWrite::cut)'),
    (0x1a3024,293,'publish_target_camera(c,c.r[18].w[0]-80u,c.r[21].w[0],c.r[29].w[0]+32u)'),
    (0x1a350c,318,'publish(c,c.r[17].w[0]-80u,c.r[21].w[0],c.r[29].w[0]+16u)'),
    # 1A2980 is the separate incremental yaw author, used for continuous
    # turns; a direct absolute yaw and an immediate zoom request are cuts.
    (0x1a2964,272,'cut_yaw(c)'),
    (0x1a3134,298,'cut(c.r[4].w[0])'),
)
FIELD_CAMERA_INCLUDE = '#include "at1_field_camera.hpp"\n'


def field_camera_original(source):
    """Only invert the authenticated prior wide projection observation."""
    from instrument_widescreen_units import INCLUDE, PREFIX_2D, SIX_2D, TAIL_2D, CALL_2D
    if CALL_2D in source:
        seam=PREFIX_2D+SIX_2D+TAIL_2D
        if not source.startswith(INCLUDE) or source.count(seam+CALL_2D)!=1 or source.count(CALL_2D)!=1:
            raise ValueError('field camera wide predecessor drift')
        source=source[len(INCLUDE):].replace(seam+CALL_2D,seam,1)
    return source


def validate_field_camera(files,image):
    for owner,lo,hi,aot,elf in FIELD_CAMERA_SPANS:
        source=files[owner].decode()
        if owner==FIELD_CAMERA_OWNER:source=field_camera_original(source)
        if sha(block(source,lo,hi).encode())!=aot or sha(image.read(lo,hi-lo))!=elf:
            raise ValueError(f'field camera source/ELF drift at {lo:08X}')
    instrument_field_camera(files[FIELD_CAMERA_OWNER].decode())
    instrument_look_at_camera(files[LOOK_AT_CAMERA_OWNER].decode())


def instrument_look_at_camera(source):
    label='L_00342308:\n'
    if source.count(label)!=1 or 'publish_look_at' in source:
        raise ValueError('source look-at camera continuation drift')
    return FIELD_CAMERA_INCLUDE+source.replace(label,label+'    ps2::field_camera::publish_look_at(c);\n',1)


def instrument_field_camera(source):
    if 'at1_field_camera' in source:raise ValueError('already field camera instrumented')
    original=field_camera_original(source)
    _,lo,hi,aot,_=FIELD_CAMERA_SPANS[0]
    if sha(block(original,lo,hi).encode())!=aot:raise ValueError('field camera complete AOT drift')
    for pc,entry,call in FIELD_CAMERA_HOOKS:
        label=f'L_{pc:08X}:\n'
        if source.count(label)!=1 or source.count(f'case {entry}u: goto L_{pc:08X};')!=1:
            raise ValueError(f'field camera continuation drift at {pc:08X}')
        source=source.replace(label,label+f'    ps2::field_camera::{call};\n',1)
    return FIELD_CAMERA_INCLUDE+source


def inverse_field_camera(source):
    if not source.startswith(FIELD_CAMERA_INCLUDE):raise ValueError('field camera include drift')
    original=source[len(FIELD_CAMERA_INCLUDE):]
    for pc,_,call in FIELD_CAMERA_HOOKS:
        label=f'L_{pc:08X}:\n';hook=f'    ps2::field_camera::{call};\n'
        if original.count(label+hook)!=1:raise ValueError('field camera hook drift')
        original=original.replace(label+hook,label,1)
    if instrument_field_camera(original)!=source:raise ValueError('field camera composition drift')
    return original


SCENE_OWNER = 'unit_002B.cpp'
SCENE_QUERIES = {
    0x1af104: (0x1af14c, 8, 143, '96700262c0c2434c9278f0c9a0a5796098485e27d1430323a4bf36861489e34c',
               'bdb84bc0fbb878bcfa45dbabf160aeb515ad5b007d3cafd1f47f3d2096cf63ec'),
    0x1af14c: (0x1af194, 186, 145, 'e4f3c67ca2b40e8822f018e9f7395999556eae9e4c137f0c12535a672bab8fff',
               'c891d21e9f34d4854d28b8db2b4ec1d6f65aeb83e5c571e9c60594974b119caf'),
}
ACTOR_DEBUG_OWNER = 'unit_002A.cpp'
ACTOR_MEMBERSHIP_SPANS = (
    (ACTOR_DEBUG_OWNER, 0x1ab3ac, 0x1abb88,
     'd7a3ab75a864bb0fa2ba34f9941a8de019d2d40dc858e40c747123792fcda4e4',
     '9758231ee8e1405a1204389b1966e48bffb72df4341e98c9cb7bfa41a8346b10'),
    (SCENE_OWNER, 0x1aed48, 0x1aed8c,
     '97a59bd1642232ef11ab126ccc9b6cf5a91337e01c91fa06c584117fbb43e35d',
     '1648fa2b8d37a457392399f481bac55b4bfb57091f6a01541ca1a540fe431f51'),
    (SCENE_OWNER, 0x1aee1c, 0x1afba8,
     'a8a1cc6421fb116792aca3aae2fb9004ef2d1600388a517327599e58b0f55a12',
     '76e2da77e046d2b59920eb254d19286f4070aa5e96f90b43e789a8b0ac3e2160'),
)
# The only caller of 1AF0A8 starts with slot 1 and bounds the repeated JAL
# by slot < 30. The indexed lookup no longer reads the adjacent room array.
ACTOR_INDEX_CALLER = (
    'unit_0031.cpp', 0x1c7934, 0x1c7c48,
    '14a9aa93e1c7cd75868026fc513feb0789a0b4c9b38639c4f032c5c384df5b33',
    '367f5d7898d91c6ec51f2e5e14f8db3ca5e9cd2e1e536cb5a4a98033d7ea1a76',
)
FIELD_INTERACTION_SPANS = (
    ACTOR_INDEX_CALLER,
    ('unit_0027.cpp', 0x19c714, 0x19c740,
     '13d3c3833623547583d4a0f565a695db952f536257a64ca20776945fff241ddc',
     '5baf415d4149b4b99e0daf88c55726f42ebe785fd45bf37b17e0b0ea4839c52d'),
    ('unit_002D.cpp', 0x1b4ffc, 0x1b5034,
     '962e35581e11846daf93da8af64886fc3c921fe380968ae00f700cdf28b39197',
     '3c025d36061600af681353f2f4902bc19e7f084c77ae7cafd8d07d6193e79aa8'),
    ('unit_0030.cpp', 0x1c1138, 0x1c11ac,
     '4ec3e47166421f853c5e7ee163b5b76bea441e5cb0ae271efde5b6eac73c64ac',
     '0725d027323249494a9f10dc0a63c86c7cd88efd602b161f40373be853230df5'),
    ('unit_0031.cpp', 0x1c50c4, 0x1c50e4,
     '380bb7f3c75a12bdcda51ed78f44be5f41e6a8bb008b154d7868dd9f77be880f',
     '3fa7daa9e658deed74373b202743502e51e6dd93caa7dbfbd3e87e815c35306f'),
    ('unit_0031.cpp', 0x1c7d64, 0x1c7fd0,
     '80552f4eddf434a5633b26c8a24e1a4e60cf6775fdff611f2bf6878ee2eb7069',
     'e8ff1e766579e2dd315c3ea574f69152a0ee0f583c11dd60f44b5ed1b26c9995'),
    ('unit_00B2.cpp', 0x3cabc8, 0x3caf60,
     '24d952e24cbbaa1f87b363e4c29a882102f9cde1f29ea313b49a2e285671c26c',
     '7ab10c97f01f535229fe65d17988ca03d059c1121d4f167d891541e012d62ed3'),
    ('unit_00B3.cpp', 0x3cd168, 0x3cd330,
     '812424996a8b3cebad603b212065049f244585433a45325ffc90c4f50ee1426a',
     'd028ddb693f8a52a549b18e98d01d792e0b896b49345878f3813a25850d1a689'),
)
FIELD_INTERACTION_DATA = (0xa78b6c, 0x28, '936adefbd5361c3e4af336143145ec98c8cdafd1be4346a5145af39b0e5a4221')


CAPTURE_OWNER = 'unit_002C.cpp'
ACTOR_UPDATE_OWNER = 'unit_002D.cpp'
ACTOR_UPDATE_SPAN = (
    ACTOR_UPDATE_OWNER, 0x1b427c, 0x1b4400,
    'a81b2992c906ed796fb02e372bbc3af58faea0b991f15725532aca0a1c4ae44f',
    'c93e71e4c67f5aca55ee2afaea3974a4b449da3913223d218907d84eaa965360',
)
CAPTURE_SPANS = (
    ('unit_002C.cpp', 0x1b248c, 0x1b24c0, '5e9b82ab3d67da0705b0fc30b20543fe666be9fe4ccb330d97e8b7b2e0481acb', '62687199a69b1bb2c25ba9016be1266d576552eb9c898c34f711e1d205e47236'),
    ('unit_002B.cpp', 0x1af380, 0x1af3ec, 'a4b5ff1097e3c417a306ada6eddf2b24c3f1cec1d0c52213c814a2024594e26e', '9c8750e5b8e99ee7a38d780fef7f4926562a4f281c86438c104592cf41407191'),
    ('unit_002D.cpp', 0x1b5034, 0x1b52c0, '4cf2651af152dcdcf89058229eb365287a711b6deff7bedeb3d7cd1af942f89d', '8c91f0dee7aabe61ed6ec05e0c6ecbf4c9f849f3aaf616908ad133db15b54afd'),
    ('unit_0009.cpp', 0x127a88, 0x127abc, '84d671a4a6e6333f2f400bbc6aa42b1c28cf5245a338f4100f4885ca3de6bdd0', '14e71b1807329d5f5d85847e4c45b4d44eac06c51ba8c554100da69107f9262d'),
    ACTOR_UPDATE_SPAN,
)


SPRITE_SPANS = (
    ('unit_0009.cpp', 0x127abc, 0x128000, '1ef380b7a1d06ed70a9f33e50dde52c8f699585fc4e897eef41b673a01c12ca9', 'a0810ada8c2eda8b915ad280122e6bc41b216a2260a855db85225c28ee344712'),
    ('unit_000A.cpp', 0x128000, 0x1287d8, 'be8eca87ec05fd91eb4f2baf8f07b30a745033641a21af9fb8e4e01cedaca189', 'feaf570485c273297a4094d0c6c1a54a4d70282091295cc43efa075143919695'),
)
# The source path enters before local corner construction. Material callbacks
# remain in their original order; publication resumes at a real source label.
ACTOR_SCENE_HOOKS = {
    0x127ca4: ('    if (ps2::at1_scene_capture::actor_scene::publish_warm_pose(c)) {\n'
                '        [[clang::musttail]] return unit_000A(c, 27u, depth);\n'
                '    }\n'
                '    if (ps2::at1_scene_capture::actor_scene::prepare(c)) goto L_00127E40;\n'),
    0x127ee0: ('    if (ps2::at1_scene_capture::actor_scene::active(c)) {\n'
                '        ps2::at1_scene_capture::actor_scene::submit(c);\n'
                '        [[clang::musttail]] return unit_000A(c, 26u, depth);\n'
                '    }\n'),
    0x127efc: ('    if (ps2::at1_scene_capture::actor_scene::active(c)) {\n'
                '        ps2::at1_scene_capture::actor_scene::submit(c);\n'
                '        [[clang::musttail]] return unit_000A(c, 26u, depth);\n'
                '    }\n'),
}


def sprite_block(source,lo,hi):
    # First body crosses an AOT translation-unit boundary; bind its entire tail.
    begin=f'L_{lo:08X}:\n';end=f'L_{hi:08X}:\n'
    if source.count(begin)!=1:raise ValueError('sprite source entry drift')
    tail=source[source.index(begin):]
    if hi==0x128000:
        if end in tail or not tail.endswith('}\n'):raise ValueError('sprite unit tail drift')
        return tail
    if tail.count(end)!=1:raise ValueError('sprite source end drift')
    return tail[:tail.index(end)]


def instrument_sprite_capture(source,owner):
    if 'at1_scene_capture' in source:raise ValueError('already sprite capture instrumented')
    row=next(row for row in SPRITE_SPANS if row[0]==owner)
    original = source
    if 'native_sprite_visible' in original:
        import instrument_widescreen_units as wide
        original = wide.visibility_original(original, owner)
    if sha(sprite_block(original,row[1],row[2]).encode())!=row[3]:raise ValueError('sprite complete AOT drift')
    if owner == 'unit_0009.cpp':
        for pc,hook in ACTOR_SCENE_HOOKS.items():
            anchor=f'L_{pc:08X}:\n'
            if source.count(anchor)!=1:raise ValueError('actor world source seam drift')
            source=source.replace(anchor,anchor+hook,1)
    else:
        if source.count('case 27u: goto L_00128740;')!=1:
            raise ValueError('actor pose epilogue dispatcher drift')
        anchor='L_00128728:\n'
        if source.count(anchor)!=1:raise ValueError('actor part completion seam drift')
        source=source.replace(anchor,anchor+'    ps2::at1_scene_capture::actor_scene::finish_part(c);\n',1)
    return '#include "at1_scene_capture.hpp"\n'+source


def inverse_sprite_capture(source):
    source=source.removeprefix('#include "at1_scene_capture.hpp"\n')
    source=source.replace('    ps2::at1_scene_capture::actor_scene::finish_part(c);\n','',1)
    for pc,hook in ACTOR_SCENE_HOOKS.items():
        anchor=f'L_{pc:08X}:\n'
        source=source.replace(anchor+hook,anchor,1)
    return source


def instrument_scene_capture(source):
    if 'at1_scene_capture' in source:
        raise ValueError('already scene capture instrumented')
    if sha(block(source, 0x1b248c, 0x1b24c0).encode()) != CAPTURE_SPANS[0][3]:
        raise ValueError('scene capture outer draw drift')
    for pc, entry, call in ((0x1b248c, 209, 'begin'), (0x1b24b0, 212, 'end')):
        if source.count(f'case {entry}u: goto L_{pc:08X};') != 1:
            raise ValueError('scene capture dispatch drift')
        label=f'L_{pc:08X}:\n'
        source=source.replace(label,label+f'    ps2::at1_scene_capture::{call}(c);\n',1)
    return '#include "at1_scene_capture.hpp"\n'+source


def inverse_scene_capture(source):
    source=source.removeprefix('#include "at1_scene_capture.hpp"\n')
    for call in ('begin','end'):
        source=source.replace(f'    ps2::at1_scene_capture::{call}(c);\n','',1)
    return source


def instrument_actor_update(source):
    _, lo, hi, digest, _ = ACTOR_UPDATE_SPAN
    if sha(block(source, lo, hi).encode()) != digest:
        raise ValueError('actor simulation update source drift')
    label = 'L_001B43EC:\n'
    if source.count(label) != 1:
        raise ValueError('actor simulation completion drift')
    return '#include "at1_scene_capture.hpp"\n' + source.replace(
        label, label + '    ps2::at1_scene_capture::actor_scene::simulation_updated(c);\n', 1)


def validate_actor_membership(files, image):
    for owner, lo, hi, _, elf in ACTOR_MEMBERSHIP_SPANS:
        if sha(image.read(lo, hi-lo)) != elf:
            raise ValueError(f'field actor registry ELF drift at {lo:08X}')
    for owner in (SCENE_OWNER, ACTOR_DEBUG_OWNER):
        instrument_scene_registry(files[owner].decode(), owner)
    owner, lo, hi, aot, elf = ACTOR_INDEX_CALLER
    if (sha(block(files[owner].decode(), lo, hi).encode()) != aot or
            sha(image.read(lo, hi-lo)) != elf):
        raise ValueError(f'field actor indexed lookup caller drift at {lo:08X}')


def remove_scene_body(source, lo, hi, replacement='', keep_entry=None):
    original = block(source, lo, hi)
    removed = [label for label in re.findall(r'^L_([0-9A-F]{8}):', original, re.M)
               if int(label, 16) != keep_entry]
    for label in removed:
        source = re.sub(rf'^    case \d+u: goto L_{label};\n', '', source, flags=re.M)
    return source.replace(original, replacement, 1)


def validate_field_interaction(files, image):
    for owner, lo, hi, aot, elf in FIELD_INTERACTION_SPANS:
        if (sha(block(files[owner].decode(), lo, hi).encode()) != aot or
                sha(image.read(lo, hi-lo)) != elf):
            raise ValueError(f'field interaction source drift at {lo:08X}')
    location, length, digest = FIELD_INTERACTION_DATA
    if sha(image.read(location, length)) != digest:
        raise ValueError('authored NPC interaction radius or angle drift')


def instrument_field_interaction(source):
    source = remove_scene_body(
        source, 0x1c7934, 0x1c7c48,
        'L_001C7934:\n    ps2::at1_field_interaction::confirm(c);\n    return;\n',
        keep_entry=0x1c7934)
    source = remove_scene_body(source, 0x1c7fb0, 0x1c7fd0)
    return '#include "at1_field_interaction.hpp"\n' + source


def instrument_scene_registry(source, owner=SCENE_OWNER):
    namespace = 'ps2::at1_scene_registry'
    include = '#include "at1_scene_registry.hpp"\n'
    if namespace in source:
        raise ValueError('already native scene registry instrumented')
    for unit, lo, hi, aot, _ in ACTOR_MEMBERSHIP_SPANS:
        if unit == owner and sha(block(source, lo, hi).encode()) != aot:
            raise ValueError(f'field actor registry source drift at {lo:08X}')

    def replace(word, value, count=1):
        nonlocal source
        if source.count(word) != count:
            raise ValueError(f'field actor registry source use drift: {word}')
        source = source.replace(word, value)

    def alter(lo, hi, rewrite):
        nonlocal source
        original = block(source, lo, hi)
        source = source.replace(original, rewrite(original), 1)

    def hook(pc, call):
        label = f'L_{pc:08X}:\n'
        replace(label, label + f'    {call}\n')

    def slot_reads(lo, hi, reg, count):
        read = f'ld32((c.r[{reg}].w[0]))'
        value = f'{namespace}::source_actor(c.r[{reg}].w[0])'
        def rewrite(original):
            if original.count(read) != count:
                raise ValueError(f'field actor registry source input drift at {lo:08X}')
            return original.replace(read, value)
        alter(lo, hi, rewrite)

    def skip(pc, reg, cost, free=False):
        suffix = ', true' if free else ''
        hook(pc, f'if ({namespace}::skip_slots(c, {reg}u, {cost}u, 0x{pc:08X}u{suffix})) return;')

    if owner == ACTOR_DEBUG_OWNER:
        slot_reads(0x1ab4b0, 0x1ab564, 15, 1)
        skip(0x1ab4b0, 16, 7)
        return include + source
    if owner != SCENE_OWNER:
        raise ValueError('unknown field actor registry unit')

    reset_pc = 0x1aed60
    after_reset = '    c.r[14].d[0] = 0ull + 0ull;\n'
    def reset_block(original):
        return (f'L_{reset_pc:08X}:\n    if ({namespace}::initialize(c)) return;\n'
                + after_reset + original.split(after_reset, 1)[1])
    alter(reset_pc, 0x1aed8c, reset_block)
    alter(0x1aee1c, 0x1aee28, lambda _: f'L_001AEE1C:\n    {namespace}::publish_player(c);\n    return;\n')

    # These are callback continuations. Keep the currently selected slot
    # through allocation, construction, teardown and free, and publish at the
    # same places where the source used to mutate the membership array.
    slot_reads(0x1aee38, 0x1aee6c, 14, 1)
    slot_reads(0x1aee88, 0x1aeedc, 16, 2)
    slot_reads(0x1aef08, 0x1aef68, 16, 2)
    skip(0x1aee38, 13, 9, free=True)
    skip(0x1aee88, 14, 9)
    skip(0x1aef08, 14, 7, free=True)
    for lo, hi, before, after, count in (
        (0x1aee38, 0x1aee6c, 'st32((c.r[14].w[0]), c.r[4].w[0])',
         f'{namespace}::source_register(c.r[14].w[0], c.r[4].w[0])', 1),
        (0x1aee88, 0x1aeedc, 'st32((c.r[16].w[0]), 0u)',
         f'{namespace}::source_register(c.r[16].w[0], 0u)', 1),
        (0x1aef08, 0x1aef68, 'st32((c.r[16].w[0]), c.r[2].w[0])',
         f'{namespace}::source_register(c.r[16].w[0], c.r[2].w[0])', 1),
        (0x1af194, 0x1af234, 'st32((c.r[16].w[0]), 0u)',
         f'{namespace}::source_register(c.r[16].w[0], 0u)', 2),
    ):
        def publisher(original):
            if original.count(before) != count:
                raise ValueError(f'field actor registry publication drift at {lo:08X}')
            return original.replace(before, after)
        alter(lo, hi, publisher)
    source = remove_scene_body(source, 0x1af0a8, 0x1af104)
    slot_reads(0x1af194, 0x1af234, 14, 1)
    slot_reads(0x1af194, 0x1af234, 16, 5)

    for pc, (end, key, entry, digest, _) in SCENE_QUERIES.items():
        resume = pc + 16
        if (sha(block(source, pc, end).encode()) != digest or
                source.count(f'case {entry}u: goto L_{pc:08X};') != 1 or
                source.count(f'case {entry+1}u: goto L_{resume:08X};') != 1):
            raise ValueError(f'field actor query dispatch drift at {pc:08X}')
        alter(pc, end, lambda _: ''.join(
            f'L_{address:08X}:\n    {namespace}::query(c, {key}u, 0x{resume:08X}u, {resumed});\n    return;\n'
            for address, resumed in ((pc, 'false'), (resume, 'true'))))

    # These are the consumers of occupied slots. Their script predicates and
    # observable callback ordering remain in the original functions.
    skip(0x1af2a4, 16, 21)
    for start, stop, cursor, address, count in (
        (0x1af250, 0x1af294, 4, 15, 1),
        (0x1af2e8, 0x1af328, 16, 15, 1),
        (0x1af348, 0x1af380, 16, 15, 1),
        (0x1af3ac, 0x1af3ec, 16, 15, 1),
        (0x1af40c, 0x1af444, 16, 15, 1),
        (0x1af478, 0x1af514, 17, 16, 2),
        (0x1af524, 0x1af59c, 17, 16, 2),
        (0x1af5d8, 0x1af650, 17, 16, 2),
        (0x1af694, 0x1af714, 17, 16, 2),
        (0x1af748, 0x1af7c0, 17, 16, 2),
        (0x1af804, 0x1af884, 17, 16, 2),
        (0x1af8d0, 0x1af94c, 17, 16, 2),
        (0x1af978, 0x1af9e8, 17, 16, 2),
        (0x1afa08, 0x1afa44, 16, 15, 1),
        (0x1afa80, 0x1afae0, 17, 16, 2),
        (0x1afb00, 0x1afb4c, 16, 15, 1),
        (0x1afb6c, 0x1afba8, 16, 15, 1),
    ):
        slot_reads(start, stop, address, count)
        skip(start, cursor, 7)
    return include + source


def block(text, lo, hi):
    a, b = f'L_{lo:08X}:\n', f'L_{hi:08X}:\n'
    if text.count(a)!=1 or text.count(b)!=1:
        raise ValueError('missing/duplicate resource seam')
    return text[text.index(a):text.index(b)]


QMAP_FIELD_ROSTER = (0x1b0088,0x1b02fc,
    '2da2aec6da3bacdbc989657cbb9ab1683f0d991f2f9ae14a03772fc3b2c3a333',
    '94aea0140dea65dac3ca0b319ef375bac0149a13b848e24fbd5224e37bb98abd')

QMAP_FIELD_BASIS = (0x1b0218,0x1b02d8,
    '9dae7b3365de80f7a899a837cbd4f030980dd69a7cbdd101982de186858cd13b',
    'f8560db41f5a36774f013ddec3da83fced822aa9fb9f11da3525d0301d78b3e3')

FIELD_REGISTRY_MEMBER = (0x1b0090,0x1b00c4,
    '5b1bcdd49b6a0d2c841add20ad63324a4df6fe76cacb7720a6b4cc78bd2869a5',
    'efe805273d6208295ea906b5594e933a0296909c4508395d1f26a4456346e046')
FIELD_REGISTRY_BOUNDS = (0x1b0138,0x1b0194,
    '204ecedde59ec0b2a9e1911bbd167718168a1fe42574180a7b7455fdf9fdbc1d',
    '574624109366bb024e116be614481d722e0a86a91436cfeffb6d1e6719b95635')


QMAP_FIELD_PROJECTION = (0x1afe60,0x1afeb0,246,
    '8ef01d3fd839cfccb6c9af16c6007f15f485107b2adac0d0c6007d2a1d0c5691',
    '2fcaeeb6d39f6ec10ac33d488c3f7924500e6884092f738d91d3bb6c60d57e01')
QMAP_FIELD_PROJECTION_CALL = (0x1b00f4,0x1b0104,
    'dd6df61a87fafbf74eb2a6928f540b7fcc389b14b8edb0b3a3972e23661c37fe',
    'f12751ae19a81f9d1a0c9dcaecc52490895e4b854482008fb2460307720f5b1f')


def validate_qmap_field_projection(source,image):
    first,last,entry,aot,elf=QMAP_FIELD_PROJECTION
    if (sha(block(source,first,last).encode())!=aot or
            sha(image.read(first,last-first))!=elf or
            source.count(f'case {entry}u: goto L_{first:08X};')!=1):
        raise ValueError('Qmap field anchor projector source drift')


def instrument_qmap_field_basis(source,image=None):
    original=source
    first,last,aot,elf=QMAP_FIELD_ROSTER
    roster=block(source,first,last)
    if sha(roster.encode())!=aot or (image is not None and sha(image.read(first,last-first))!=elf):
        raise ValueError('Qmap field registry continuations drift')
    lo,hi,aot,elf=QMAP_FIELD_PROJECTION_CALL
    projection=block(original,lo,hi)
    if sha(projection.encode())!=aot or (image is not None and sha(image.read(lo,hi-lo))!=elf):
        raise ValueError('Qmap field anchor projector call drift')
    projector='ps2::at1_qmap_atlas::field_registry_projection'
    raw='if (depth < kMaxDepth) unit_002B(c, 246u, depth + 1u);'
    if projection.count(raw)!=1:raise ValueError('Qmap field anchor projector dispatch drift')
    selected=(f'if (depth < kMaxDepth) {{ '
              f'if ({projector}.active()) {projector}.project<unit_002B>(c,depth+1u); '
              f'else unit_002B(c, 246u, depth + 1u); }}')
    projected=roster.replace(projection,projection.replace(raw,selected,1),1)
    finish='ps2::at1_qmap_atlas::finish_qmap_run();'
    stop=projector+'.end(); '+finish
    bounded=(projected.replace('return;', '{ '+stop+' return; }')
                      .replace('preempt(c)', 'ps2::at1_qmap_atlas::preempt_field_scene(c)')
                      .replace('L_001B0194:\n', 'L_001B0194:\n    '+finish+'\n',1)
                      .replace('L_001B0088:\n', f'L_001B0088:\n    {projector}.begin(c);\n',1))
    source=source.replace(roster,bounded,1)
    exit_label='L_001B02FC:\n'
    if source.count(exit_label)!=1:raise ValueError('Qmap field registry exit drift')
    source=source.replace(exit_label,exit_label+'    '+stop+'\n',1)

    lo,hi,aot,elf=QMAP_FIELD_BASIS
    body=block(source,lo,hi)
    if sha(block(original,lo,hi).encode())!=aot or (
            image is not None and sha(image.read(lo,hi-lo))!=elf):
        raise ValueError('Qmap field-scene complete basis drift')
    call='    { c.r[31].sd[0] = static_cast<std::int32_t>(0x001B02D8u);'
    if body.count(call)!=1:raise ValueError('Qmap field-scene dispatch drift')
    owned=('L_001B0218:\n'
           '    if (!ps2::at1_qmap_atlas::route_field_scene_item<unit_0017>(c,depth)) '
           f'{{ {projector}.end(); return; }}\n')
    source = source.replace(body,owned,1)
    for pc in (0x1b01ec,0x1b02d8):
        label=f'L_{pc:08X}:\n'
        start=source.index(label)+len(label)
        read='set32(c.r[15], ld32((c.r[16].w[0])));'
        first=source.index(read,start)
        if source.find('\nL_',start,first)!=-1:
            raise ValueError('Qmap field roster cursor drift')
        source=source[:first]+source[first:].replace(
            read,'set32(c.r[15], ps2::at1_qmap_atlas::field_room_has_placement(c));',1)
    member, bounds = (block(source,lo,hi) for lo,hi,_,_ in (FIELD_REGISTRY_MEMBER, FIELD_REGISTRY_BOUNDS))
    for body,(lo,hi,aot,elf) in ((member, FIELD_REGISTRY_MEMBER), (bounds, FIELD_REGISTRY_BOUNDS)):
        if sha(body.encode())!=aot or (image is not None and sha(image.read(lo,hi-lo))!=elf):
            raise ValueError('Qmap field registry body drift')
    for entry,at in ((11,0x1b0090),(12,0x1b0094),(21,0x1b0138)):
        if source.count(f'case {entry}u: goto L_{at:08X};')!=1:
            raise ValueError('Qmap field registry entry drift')
    native_member = ''
    for pc,begin in ((0x1b0090,'true'),(0x1b0094,'false')):
        native_member += (f'L_{pc:08X}:\n'
            f'    switch (ps2::at1_qmap_atlas::select_field_registry_member<{begin}>(c)) {{\n'
            '    case ps2::at1_qmap_atlas::RegistryMember::end: goto L_001B02FC;\n'
            '    case ps2::at1_qmap_atlas::RegistryMember::skip: goto L_001B02EC;\n'
            '    case ps2::at1_qmap_atlas::RegistryMember::candidate: goto L_001B00C4;\n'
            '    }\n')
    source = source.replace(member,native_member,1)
    source = source.replace(bounds,'L_001B0138:\n'
        '    if (ps2::at1_qmap_atlas::select_field_registry_bounds(c)) goto L_001B01A4;\n',1)
    return '#include "at1_qmap_atlas.hpp"\n'+source


WORLD_FREE_OWNER='unit_00B6.cpp'
WORLD_FREE_SPAN=(0x3dbf5c,0x3dbfb4,'ed659708a84f7213df1c624d48f55f9602989bc2d7e180d873f5fb2b40823aab','354d5c833b62a3c3861644d24da1aead7d5856ec1fa56ff737ba10028812a73b')
def instrument_world_free(source,image=None):
    lo,hi,aot,elf=WORLD_FREE_SPAN
    if sha(block(source,lo,hi).encode())!=aot or (image is not None and sha(image.read(lo,hi-lo))!=elf):
        raise ValueError('native scene allocation-free owner drift')
    label=f'L_{lo:08X}:\n'
    hook=('    ps2::at1_room_objects_source::retire_allocation(c.r[16].w[0]);\n'
          '    ps2::at1_scene_lists::stage_environment::retire_allocation(c.r[16].w[0]);\n'
          '    ps2::at1_geometry::world_allocation_freed(c.r[16].w[0], ps2::guest_source_ram());\n')
    return '#include "at1_scene_lists.hpp"\n#include "at1_room_objects_source.hpp"\n#include "at1_guest_source_ram.hpp"\n'+source.replace(label,label+hook,1)


QMAP_OWNER = 'unit_0017.cpp'
QMAP_SPANS = (
    (0x15c000, 0x15c33c, 1, '8918ea41c7bbbb27752aeacd0c6f7b23c342aceb50ee4798e95ab74dedb7ab24',
     '13528b89f6f8e77fb947ec77bea1616145d654f3b8d507c373ed9a3ecb47c63c'),
    (0x15c33c, 0x15cad0, 15, '733d8145fe9f51f201159f4f8b696367d8a60c5824761b8756f15ff17b43c633',
     '5600c4a4a4c9d9728bd3edb650d80204e3c7dd1fd917e717e61fba66f1e7bfa5'),
    (0x15cad0, 0x15d184, 29, '5718f1d4aacf3be708bdf50b1ef268555018bff26cfd324eff50d5b2f6e000ef',
     '5a686704d8c24d4c719cce365df46c8edc68d70730451db9f664580e9b3addb0'),
    (0x15d184, 0x15d848, 42, '1a628cb6aec0974ed9f4054825caae6325ad6a14b5fd8a8c4841ba8feaf899e8',
     '95d36fd1cb710a8c4039e2ce0cb7bdaf55754905e69005559106b290b1ea903e'),
    (0x15d848, 0x15e034, 56, '79d1092d5f6f3ecd3cf00938106abb4e484dd6d2f99854a91dc1b65e3ebf623d',
     'b644e2f1856fe811d62788d2641b60424d14889335eec2366f6c74e0a609da9a'),
    (0x15f5c4, 0x15f63c, 126, 'dd276c7ec3ee767a2cec25854660a863639919f834c6f3cb0b4139b22c770a4b',
     '184752b2bd152e96848935fc12919cdc4146326823785ac3f40132856711bf2b'),
    (0x15f63c, 0x15f730, 127, '13ab4a38b1474785360c381dea22847d1c630c2ab224e8dc1b3a9d832e02569a',
     '472396939e543258d0c87f22d338538b39c12a459f540f7559265a9698c1aea9'),
    (0x15f730, 0x15f840, 132, '664288cb1b57fcfc274a48c4f86ac051078c928fd4f45c7e6adcecb037aa8837',
     'c905d67b4196273169b3568fe1aa4d6c6fbd3148b673afb368ff7ce5f4680e26'),
)


def instrument_qmap_atlas(source, image=None):
    if 'at1_qmap_atlas' in source:
        raise ValueError('already Qmap atlas instrumented')
    pinned = source
    if '.observe_q38(' in source:
        from instrument_widescreen_units import q38_sprite_original
        pinned = q38_sprite_original(source)
    for lo, hi, entry, aot, elf in QMAP_SPANS:
        if (sha(block(pinned, lo, hi).encode()) != aot or
                (image is not None and sha(image.read(lo, hi-lo)) != elf) or
                source.count(f'case {entry}u: goto L_{lo:08X};') != 1):
            raise ValueError(f'Qmap atlas AOT/ELF drift at {lo:08X}')
    # This is the live local-list (non-perspective) candidate rectangle.
    # Its callers, depth handling and their resume points remain unchanged.
    local_bounds = block(source, 0x15f5c4, 0x15f63c)
    source = source.replace(local_bounds, 'L_0015F5C4:\n'
        '    ps2::at1_qmap_atlas::test_local_list_bounds(c);\n'
        '    return;\n', 1)
    local_roster = block(source, 0x15f63c, 0x15f730)
    local_replacement = ''
    for entry, pc in enumerate((0x15f63c, 0x15f6dc, 0x15f6f0, 0x15f704, 0x15f710), 127):
        label=f'L_{pc:08X}:'
        if local_roster.count(label+'\n') != 1 or source.count(f'case {entry}u: goto {label[:-1]};') != 1:
            raise ValueError('Qmap local roster continuation drift')
        local_replacement += (f'{label}\n'
            f'    ps2::at1_qmap_atlas::route_local_list<unit_0017>(c, 0x{pc:08X}u, depth);\n'
            '    return;\n')
    source = source.replace(local_roster, local_replacement, 1)
    # Keep the original Qmap dispatch and return PC after replacing its actual matrix producer.
    basis = block(source, 0x15f428, 0x15f4f4)
    if sha(basis.encode()) != '3f3bf3aac0d4a14b9b2cd5afaf4cb54c2e46ca5cc6e82a3b365bf4a2e6739b67':
        raise ValueError('Qmap field-record matrix AOT drift')
    call = '    { c.r[31].sd[0] = static_cast<std::int32_t>(0x0015F4F4u);'
    if basis.count(call) != 1:
        raise ValueError('Qmap field-record dispatch drift')
    source = source.replace(basis, 'L_0015F428:\n'
                            '    ps2::at1_qmap_atlas::prepare_field_record_basis<false>(c);\n'
                            + basis[basis.index(call):], 1)
    # The five source owners retain their material/game callbacks and actual
    # continuation PCs. Retire all CPU vertex projection, culling and packet
    # authoring bodies; original and sampled frames share the same resource.
    import re
    for kind,lo,hi in ((0,0x15c000,0x15c33c),(1,0x15c33c,0x15cad0),
                       (2,0x15cad0,0x15d184),(4,0x15d184,0x15d848),
                       (3,0x15d848,0x15e034)):
        original=block(source,lo,hi)
        owned=''.join(f'L_{pc}:\n'
            f'    ps2::at1_qmap_atlas::render_world<{kind}>(c, 0x{pc}u, depth);\n'
            '    return;\n' for pc in re.findall(r'^L_([0-9A-F]{8}):$',original,re.MULTILINE))
        source=source.replace(original,owned,1)
    # Replace the complete pinned per-item owner. Keep each authentic
    # resume entry and the exact tail-dispatch policy for the live kind table.
    roster = block(source, 0x15f730, 0x15f840)
    entries = (0x15f730, 0x15f758, 0x15f764, 0x15f790, 0x15f79c, 0x15f7a4, 0x15f7b0,
               0x15f7b8, 0x15f7c4, 0x15f7cc, 0x15f7d8, 0x15f7e0, 0x15f7ec, 0x15f82c)
    replacement = ''
    for i, pc in enumerate(entries):
        label = f'L_{pc:08X}:'
        if roster.count(label) != 1 or source.count(f'case {132+i}u: goto {label[:-1]};') != 1:
            raise ValueError('Qmap regular item continuation drift')
        replacement += (f'{label}\n'
            f'    if (ps2::at1_qmap_atlas::route_item<unit_0016,unit_0017,unit_0005>(c, 0x{pc:08X}u, depth))\n'
            '        goto AT1_QMAP_KIND_DISPATCH;\n'
            '    return;\n')
    replacement += ('AT1_QMAP_KIND_DISPATCH:\n'
        '    if (c.pc - 0x0015C000u < 16384u) {\n'
        '        entry = entries_0017[(c.pc - 0x0015C000u) >> 2];\n'
        '        if (entry) goto dispatch_entry;\n'
        '    }\n'
        '    [[clang::musttail]] return dispatch(c, 0u, depth);\n')
    source = source.replace(roster, replacement, 1)
    return '#include "at1_qmap_atlas.hpp"\n' + source
