"""Source-bound scene registry, actor capture and sprite AOT modules.

The resource transform composes these modules, but scene seams can be inspected
and instrumented independently. Native handlers retain their own runtime guards;
these build-time transforms preserve every original fallthrough instruction.
"""
import hashlib


def sha(data):
    return hashlib.sha256(data).hexdigest()


# Source camera pose is captured from the original temporary camera-world
# matrix after all field simulation/shake and the view publication complete.
FIELD_CAMERA_OWNER = 'unit_0028.cpp'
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
)
FIELD_CAMERA_HOOKS = (
    (0x1a1fa8,250,'publish(c,c.r[18].w[0]-80u,c.r[30].w[0],c.r[29].w[0]+32u,true)'),
    (0x1a271c,269,'publish(c,c.r[18].w[0]-80u,c.r[21].w[0],c.r[29].w[0]+48u)'),
    (0x1a2c98,284,'publish(c,c.r[18].w[0]-80u,c.r[21].w[0],c.r[29].w[0]+32u,true)'),
    (0x1a3024,293,'publish(c,c.r[18].w[0]-80u,c.r[21].w[0],c.r[29].w[0]+32u)'),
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


CAPTURE_OWNER = 'unit_002C.cpp'
CAPTURE_SPANS = (
    ('unit_002C.cpp', 0x1b248c, 0x1b24c0, '5e9b82ab3d67da0705b0fc30b20543fe666be9fe4ccb330d97e8b7b2e0481acb', '62687199a69b1bb2c25ba9016be1266d576552eb9c898c34f711e1d205e47236'),
    ('unit_002B.cpp', 0x1af380, 0x1af3ec, 'a4b5ff1097e3c417a306ada6eddf2b24c3f1cec1d0c52213c814a2024594e26e', '9c8750e5b8e99ee7a38d780fef7f4926562a4f281c86438c104592cf41407191'),
    ('unit_002D.cpp', 0x1b5034, 0x1b52c0, '4cf2651af152dcdcf89058229eb365287a711b6deff7bedeb3d7cd1af942f89d', '8c91f0dee7aabe61ed6ec05e0c6ecbf4c9f849f3aaf616908ad133db15b54afd'),
    ('unit_0009.cpp', 0x127a88, 0x127abc, '84d671a4a6e6333f2f400bbc6aa42b1c28cf5245a338f4100f4885ca3de6bdd0', '14e71b1807329d5f5d85847e4c45b4d44eac06c51ba8c554100da69107f9262d'),
)


SPRITE_SPANS = (
    ('unit_0009.cpp', 0x127abc, 0x128000, '1ef380b7a1d06ed70a9f33e50dde52c8f699585fc4e897eef41b673a01c12ca9', 'a0810ada8c2eda8b915ad280122e6bc41b216a2260a855db85225c28ee344712'),
    ('unit_000A.cpp', 0x128000, 0x1287d8, 'be8eca87ec05fd91eb4f2baf8f07b30a745033641a21af9fb8e4e01cedaca189', 'feaf570485c273297a4094d0c6c1a54a4d70282091295cc43efa075143919695'),
)
ACTOR_QUAD_RESERVES = (0x12820c, 0x1285c0)
ACTOR_QUAD_HOOK = '    ps2::at1_scene_capture::actor_motion::reserve(c, 4);\n'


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
    if owner == 'unit_000A.cpp' and source.startswith('#include "at1_battle_pointer.hpp"\n'):
        import instrument_battle_pointer_units as battle
        original = battle.observer_original(owner, source)
    if 'native_sprite_visible' in original:
        import instrument_widescreen_units as wide
        original = wide.visibility_original(original, owner)
    if sha(sprite_block(original,row[1],row[2]).encode())!=row[3]:raise ValueError('sprite complete AOT drift')
    pc,call=(0x127f08,'sprite_begin') if owner=='unit_0009.cpp' else (0x128728,'sprite_end')
    label=f'L_{pc:08X}:\n'
    if source.count(label)!=1:raise ValueError('sprite hook seam drift')
    if owner == 'unit_000A.cpp':
        for reserve in ACTOR_QUAD_RESERVES:
            anchor=f'L_{reserve:08X}:\n'
            if source.count(anchor)!=1:raise ValueError('actor quad reserve seam drift')
            source=source.replace(anchor,anchor+ACTOR_QUAD_HOOK,1)
    return '#include "at1_scene_capture.hpp"\n'+source.replace(label,label+f'    ps2::at1_scene_capture::{call}(c);\n',1)


def inverse_sprite_capture(source):
    source=source.removeprefix('#include "at1_scene_capture.hpp"\n')
    for call in ('sprite_begin','sprite_end'):source=source.replace(f'    ps2::at1_scene_capture::{call}(c);\n','',1)
    for reserve in ACTOR_QUAD_RESERVES:
        anchor=f'L_{reserve:08X}:\n'
        source=source.replace(anchor+ACTOR_QUAD_HOOK,anchor,1)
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


def instrument_scene_registry(source):
    if 'at1_scene_registry' in source:
        raise ValueError('already native scene registry instrumented')
    for pc, (end, key, entry, digest, _) in SCENE_QUERIES.items():
        if (sha(block(source, pc, end).encode()) != digest or
                source.count(f'case {entry}u: goto L_{pc:08X};') != 1):
            raise ValueError('native scene registry complete AOT/entry drift')
    for pc, (_, key, _, _, _) in SCENE_QUERIES.items():
        label = f'L_{pc:08X}:\n'
        source = source.replace(label, label +
            f'    if (ps2::at1_scene_registry::query(c, {key}u)) return;\n', 1)
    return '#include "at1_scene_registry.hpp"\n' + source


def inverse_scene_registry(source):
    source = source.removeprefix('#include "at1_scene_registry.hpp"\n')
    for _, key, _, _, _ in SCENE_QUERIES.values():
        source = source.replace(f'    if (ps2::at1_scene_registry::query(c, {key}u)) return;\n', '', 1)
    return source


def block(text, lo, hi):
    a, b = f'L_{lo:08X}:\n', f'L_{hi:08X}:\n'
    if text.count(a)!=1 or text.count(b)!=1:
        raise ValueError('missing/duplicate resource seam')
    return text[text.index(a):text.index(b)]


QMAP_FIELD_BASIS = (0x1b0218,0x1b02d8,
    '9dae7b3365de80f7a899a837cbd4f030980dd69a7cbdd101982de186858cd13b',
    'f8560db41f5a36774f013ddec3da83fced822aa9fb9f11da3525d0301d78b3e3')

FIELD_REGISTRY_MEMBER = (0x1b0090,0x1b00c4,
    '5b1bcdd49b6a0d2c841add20ad63324a4df6fe76cacb7720a6b4cc78bd2869a5',
    'efe805273d6208295ea906b5594e933a0296909c4508395d1f26a4456346e046')
FIELD_REGISTRY_BOUNDS = (0x1b0138,0x1b0194,
    '204ecedde59ec0b2a9e1911bbd167718168a1fe42574180a7b7455fdf9fdbc1d',
    '574624109366bb024e116be614481d722e0a86a91436cfeffb6d1e6719b95635')


def instrument_qmap_field_basis(source,image=None):
    lo,hi,aot,elf=QMAP_FIELD_BASIS
    body=block(source,lo,hi)
    if sha(body.encode())!=aot or (image is not None and sha(image.read(lo,hi-lo))!=elf):
        raise ValueError('Qmap field-scene complete basis drift')
    call='    { c.r[31].sd[0] = static_cast<std::int32_t>(0x001B02D8u);'
    if body.count(call)!=1:raise ValueError('Qmap field-scene dispatch drift')
    owned='L_001B0218:\n    ps2::at1_qmap_atlas::prepare_field_scene_basis(c);\n'+body[body.index(call):]
    source = source.replace(body,owned,1)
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


QMAP_OWNER = 'unit_0017.cpp'
QMAP_SIDE_GATES = {
    reg: (f'    if (c.r[{reg}].d[0] == 0ull) {{ c.r[16].d[0] = ld64((c.r[29].w[0] + 256u));'
          '  goto L_0015CABC; }\n')
    for reg in (11, 10)
}
QMAP_SPRITE_GATES = {
    reg: (f'    if (c.r[{reg}].d[0] == 0ull) {{ c.r[16].d[0] = ld64((c.r[29].w[0] + 160u));'
          '  goto L_0015C328; }\n')
    for reg in (11, 10)
}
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
    prep = block(source, 0x15c33c, 0x15c4dc)
    source = source.replace(prep, 'L_0015C33C:\n'
                            '    ps2::at1_qmap_atlas::prepare_source_corners<4>(c);\n', 1)
    # Compact Qmap records share the same native intake, with their original
    # signed 16-bit source layout, homogeneous constants and alpha rule.
    for kind, count, lo, hi in ((2,2,0x15cad0,0x15cc18),
                                (4,2,0x15d184,0x15d2dc),
                                (3,4,0x15d848,0x15da48)):
        prep = block(source,lo,hi)
        replacement = (f'L_{lo:08X}:\n'
            f'    ps2::at1_qmap_atlas::prepare_source_corners<{count},{kind}>(c);\n')
        if kind == 3:
            if source.count('case 57u: goto L_0015D910;') != 1:
                raise ValueError('Qmap compact quad intake continuation drift')
            replacement += (f'    goto L_{hi:08X};\nL_0015D910:\n'
                '    ps2::at1_qmap_atlas::prepare_source_corners<4,3,true>(c);\n')
        source = source.replace(prep,replacement,1)
    for lo,hi,entry in ((0x15cc18,0x15cca8,30),
                       (0x15d2dc,0x15d36c,43),
                       (0x15da48,0x15dad8,58)):
        if source.count(f'case {entry}u: goto L_{lo:08X};') != 1:
            raise ValueError('Qmap compact projection continuation drift')
        projector = block(source,lo,hi)
        source = source.replace(projector,f'L_{lo:08X}:\n'
            f'    if (!ps2::at1_qmap_atlas::project_corners<0x{lo:08X}u>(c, '
            '[](const ps2::Cpu &) noexcept {})) return;\n',1)
    for lo,count,entry,finish in ((0x15cdd4,2,31,0x15d170),
                                 (0x15d498,2,44,0x15d834),
                                 (0x15dc14,4,59,0x15e020)):
        label = f'L_{lo:08X}:\n'
        if source.count(f'case {entry}u: goto L_{lo:08X};') != 1:
            raise ValueError('Qmap compact clip continuation drift')
        at = source.index(label)+len(label)
        projected,saved = (96,160) if count==2 else (160,256)
        gate = (f'    c.budget -= 2;\n    if (c.r[11].d[0] == 0ull) {{ '
                f'c.r[16].d[0] = ld64((c.r[29].w[0] + {saved}u));  goto L_{finish:08X}; }}\n')
        if source.count(gate) != 1:
            raise ValueError('Qmap compact clip completion drift')
        end = source.index('L_0015D510:\n',at) if lo==0x15d498 else source.index(gate,at)
        replacement = (f'    if (!ps2::at1_qmap_atlas::accumulate_clip_flags<{projected},{count},'
                       f'0x{lo:08X}u>(c)) return;\n')
        if lo==0x15d498:
            replacement += '    goto L_0015D514;\n'
        source = source[:at]+replacement+source[end:]
    for lo,hi,quad,handle,charge,kind in ((0x15d0ac,0x15d16c,False,20,48,2),
                                    (0x15d770,0x15d830,False,20,48,4),
                                    (0x15df0c,0x15e01c,True,40,68,3)):
        emitter = block(source,lo,hi)
        if not emitter.endswith(f'    c.budget -= {charge};\n'):
            raise ValueError('Qmap compact packet writer drift')
        source = source.replace(emitter,f'L_{lo:08X}:\n'
            f'    ps2::at1_qmap_atlas::emit_qmap_packet<{str(quad).lower()},{handle}>(c);\n'
            +(f'    ps2::at1_qmap_atlas::written_rect<{kind}>(c);\n' if not quad else '')
            +f'    c.budget -= {charge};\n',1)
    # Retire the authenticated 4-corner homogeneous projector, but retain
    # the original dispatch target for a budget-preempted invocation.
    projector = block(source, 0x15c4dc, 0x15c56c)
    if source.count('case 16u: goto L_0015C4DC;') != 1:
        raise ValueError('Qmap quad projector continuation drift')
    source = source.replace(projector, 'L_0015C4DC:\n'
                            '    if (!ps2::at1_qmap_atlas::project_quad_corners(c)) return;\n', 1)
    # Keep the four horizontal/vertical decisions and writer continuation
    # after retiring their pinned per-corner flag/depth loop.
    clip_label = 'L_0015C6A8:\n'
    first_gate = '    c.budget -= 2;\n' + QMAP_SIDE_GATES[11]
    if source.count(clip_label) != 1 or source.count(first_gate) != 1 or \
            source.count('case 17u: goto L_0015C6A8;') != 1:
        raise ValueError('Qmap quad clip accumulator drift')
    clip_start = source.index(clip_label) + len(clip_label)
    clip_end = source.index(first_gate, clip_start)
    source = (source[:clip_start] +
              '    if (!ps2::at1_qmap_atlas::accumulate_clip_flags<160,4,0x15C6A8u>(c)) return;\n' +
              source[clip_end:])
    for lo, hi, gates, method in (
        (0x15c33c, 0x15cad0, QMAP_SIDE_GATES, 'quad'),
        (0x15c000, 0x15c33c, QMAP_SPRITE_GATES, 'sprite'),
    ):
        # These two horizontal branches are adjacent; there are no labels,
        # writes, callbacks or preemption points between their tests.
        gate_pair = ''.join('    c.budget -= 2;\n' + gates[r] for r in (11, 10))
        if block(source, lo, hi).count(gate_pair) != 1 or source.count(gate_pair) != 1:
            raise ValueError(f'Qmap {method} horizontal gates drift')
        routed = gates[11].replace('c.r[11].d[0] == 0ull)',
            f'ps2::at1_qmap_atlas::reject_{method}_horizontal(c, ps2::g_options.widescreen))')
        source = source.replace(gate_pair, routed, 1)
    # Both compact sprites use the identical PACKED shape but have their
    # own exact return PC and source layout, including type 4 alpha state.
    for kind,lo,hi,finish in ((2,0x15cad0,0x15d184,'L_0015D170'),
                              (4,0x15d184,0x15d848,'L_0015D834')):
        compact_gates = ''.join('    c.budget -= 2;\n' +
            QMAP_SPRITE_GATES[r].replace('L_0015C328',finish) for r in (11,10))
        compact = block(source,lo,hi)
        if compact.count(compact_gates)!=1:
            raise ValueError('Qmap compact sprite horizontal gates drift')
        compact_wide = QMAP_SPRITE_GATES[11].replace('c.r[11].d[0] == 0ull)',
            f'ps2::at1_qmap_atlas::reject_sprite_horizontal<{kind}>(c, ps2::g_options.widescreen))').replace(
            'L_0015C328',finish)
        source=source.replace(compact,compact.replace(compact_gates,compact_wide,1),1)
    compact_quad = block(source,0x15d848,0x15e034)
    quad_gates = ''.join('    c.budget -= 2;\n' +
        QMAP_SIDE_GATES[r].replace('L_0015CABC','L_0015E020') for r in (11,10))
    if compact_quad.count(quad_gates)!=1:
        raise ValueError('Qmap compact quad horizontal gates drift')
    quad_wide = QMAP_SIDE_GATES[11].replace('c.r[11].d[0] == 0ull)',
        'ps2::at1_qmap_atlas::reject_compact_quad_horizontal(c, ps2::g_options.widescreen))').replace(
        'L_0015CABC','L_0015E020')
    source=source.replace(compact_quad,compact_quad.replace(quad_gates,quad_wide,1),1)
    # The entire sprite unit is already pinned above. Keep the earlier
    # material/reserve callbacks and replace only the actual emitter.
    emitter = block(source, 0x15c264, 0x15c324)
    if not emitter.endswith('    c.budget -= 48;\n'):
        raise ValueError('Qmap sprite packet writer drift')
    source = source.replace(emitter, 'L_0015C264:\n'
        '    ps2::at1_qmap_atlas::emit_sprite_packet(c);\n'
        '    ps2::at1_qmap_atlas::written_sprite(c);\n'
        '    c.budget -= 48;\n', 1)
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
    emitter = block(source, 0x15c9a8, 0x15cab8)
    if not emitter.endswith('    c.budget -= 68;\n'):
        raise ValueError('Qmap quad packet writer drift')
    source = source.replace(emitter, 'L_0015C9A8:\n'
        '    ps2::at1_qmap_atlas::emit_quad_packet(c);\n'
        '    ps2::at1_qmap_atlas::written_quad(c);\n'
        '    c.budget -= 68;\n', 1)
    emitter = block(source, 0x15df0c, 0x15e01c)
    if not emitter.endswith('    c.budget -= 68;\n'):
        raise ValueError('Qmap compact quad packet writer drift')
    source = source.replace(emitter, 'L_0015DF0C:\n'
        '    ps2::at1_qmap_atlas::emit_qmap_packet<true,40>(c);\n'
        '    ps2::at1_qmap_atlas::written_quad<3>(c);\n'
        '    c.budget -= 68;\n', 1)
    return '#include "at1_qmap_motion.hpp"\n#include "ps2/system.hpp"\n' + source
