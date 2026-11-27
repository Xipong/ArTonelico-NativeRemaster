"""Source-bound scene registry, actor capture and sprite AOT modules.

The resource transform composes these modules, but scene seams can be inspected
and instrumented independently. Native handlers retain their own runtime guards;
these build-time transforms preserve every original fallthrough instruction.
"""
import hashlib


def sha(data):
    return hashlib.sha256(data).hexdigest()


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
    return '#include "at1_scene_capture.hpp"\n'+source.replace(label,label+f'    ps2::at1_scene_capture::{call}(c);\n',1)


def inverse_sprite_capture(source):
    source=source.removeprefix('#include "at1_scene_capture.hpp"\n')
    for call in ('sprite_begin','sprite_end'):source=source.replace(f'    ps2::at1_scene_capture::{call}(c);\n','',1)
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


QMAP_OWNER = 'unit_0017.cpp'
QMAP_SIDE_GATES = {
    reg: (f'    if (c.r[{reg}].d[0] == 0ull) {{ c.r[16].d[0] = ld64((c.r[29].w[0] + 256u));'
          '  goto L_0015CABC; }\n')
    for reg in (11, 10)
}
QMAP_SPANS = (
    (0x15c33c, 0x15cad0, 15, '733d8145fe9f51f201159f4f8b696367d8a60c5824761b8756f15ff17b43c633',
     '5600c4a4a4c9d9728bd3edb650d80204e3c7dd1fd917e717e61fba66f1e7bfa5'),
    (0x15f730, 0x15f840, 132, '664288cb1b57fcfc274a48c4f86ac051078c928fd4f45c7e6adcecb037aa8837',
     'c905d67b4196273169b3568fe1aa4d6c6fbd3148b673afb368ff7ce5f4680e26'),
)


# Native side shading also reads the source fog-light policy. Its helper
# is a no-op in this ELF; retain that identity guard when bypassing the GIF writer.
QMAP_SHADING_ELF = (
    (0x135bdc, 0x135d78, 'adf7732ecbe49a724be7bb1ebd2e67615705514a51de349fd96f4bd0b644b26b'),
    (0x135644, 0x135bdc, 'd08642a1ee32891a5885a71e5fdfbef7c67bf7a6333066e3eee3df903712d47f'),
    (0x58ebb8, 0x58ebdc, '9d15774151214da06169a694d902b93204e39a1044d1c94282363cfa8f02e7af'),
    (0xa770a0, 0xa770b4, 'eaed9744f3ac23a628f9394d033c8c5d11e5f7bacdc04157afbb2632be7a5eab'),
    (0x19df70, 0x19e0c8, '1e5f918098af0261f042d378e058efd41435ad15bf3b7a2e35ff710a3da1b9f0'),
    (0x1c26e8, 0x1c26f0, '6d64edf91449c1b17746c1ef18afa2eb25c70bdf1322ab3df5a2630993b7e2f1'),
)

def instrument_qmap_atlas(source, image=None, *, private_side_probe=False):
    if 'at1_qmap_atlas' in source:
        raise ValueError('already Qmap atlas instrumented')
    for lo, hi, entry, aot, elf in QMAP_SPANS:
        if (sha(block(source, lo, hi).encode()) != aot or
                (image is not None and sha(image.read(lo, hi-lo)) != elf) or
                source.count(f'case {entry}u: goto L_{lo:08X};') != 1):
            raise ValueError(f'Qmap atlas AOT/ELF drift at {lo:08X}')
    if image is not None:
        for lo, hi, digest in QMAP_SHADING_ELF:
            if sha(image.read(lo, hi-lo)) != digest:
                raise ValueError(f'Qmap native shading ELF drift at {lo:08X}')
    writer = block(source, 0x15c33c, 0x15cad0)
    for reg, gate in QMAP_SIDE_GATES.items():
        if writer.count(gate) != 1 or source.count(gate) != 1:
            raise ValueError('Qmap atlas side gate drift')
        # Replace the horizontal decision, not just its rejected arm.
        # The delay-slot restore still executes on every actual rejection.
        # The independent historical QA probe retains its original gate.
        predicate = (f'c.r[{reg}].d[0] == 0ull && !ps2::at1_qmap_atlas::route_side(c, ps2::g_options.widescreen)'
                     if private_side_probe else
                     f'ps2::at1_qmap_atlas::reject_visibility(c, ps2::g_options.widescreen, {reg}u)')
        routed = gate.replace(f'c.r[{reg}].d[0] == 0ull)', predicate + ')')
        source = source.replace(gate, routed, 1)
    # The production writer no longer omits packets in favor of side
    # records; there is nothing to publish before texture/CLUT uploads.
    # Keep the historical seam in the explicitly constructed QA writer only.
    if private_side_probe:
        hook = '    ps2::at1_qmap_atlas::before_material_upload(c);\n'
        for seam in ('L_0015C928:\n', 'L_0015C974:\n'):
            if writer.count(seam)!=1 or source.count(seam)!=1:
                raise ValueError('Qmap material upload seam drift')
            source = source.replace(seam, seam+hook, 1)
    return '#include "at1_qmap_atlas.hpp"\n#include "ps2/system.hpp"\n' + source.replace(
        '    c.budget -= 68;\nL_0015CAB8:\n',
        '    ps2::at1_qmap_atlas::written_quad(c);\n    c.budget -= 68;\nL_0015CAB8:\n', 1)
