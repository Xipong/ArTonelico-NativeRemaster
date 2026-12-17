"""Field movement ownership and authored material coverage from the admitted ELF."""
from aot_stage import retail_image, sha


RULES_BEGIN = 0xA0BBEC
RULES_END = 0xA0C1D4
RULES_HASH = '1c6dd1b2dabc8c8209048369e4910476eaa1bd19e2bea39a924a15aad904af1c'
EMPTY_SHAPE = 21
COVERAGE = 'at1_field_coverage_bindings.hpp'


def coverage_rules(image):
    if sha(image.read(RULES_BEGIN, RULES_END - RULES_BEGIN)) != RULES_HASH:
        raise ValueError('field material coverage table drift')
    rules = []
    for shape in range(EMPTY_SHAPE):
        dispatcher = image.u32(RULES_BEGIN + 4 * shape)
        offsets = [word & 0xFFFF for offset in range(0, 32, 4)
                   if (word := image.u32(dispatcher + offset)) >> 16 == 0x25CE]
        if len(offsets) != 1 or offsets[0] < 0x8000:
            raise ValueError(f'field coverage dispatcher drift for shape {shape}')
        table = 0xA00000 + offsets[0]
        if table < RULES_BEGIN or table + 4 * EMPTY_SHAPE > RULES_END:
            raise ValueError('field coverage jump table out of bounds')
        row = []
        for covered_by in range(EMPTY_SHAPE):
            leaf = image.u32(table + 4 * covered_by)
            if leaf == 0x1A7520:
                # This entry branches into the common return after assigning 21.
                value = EMPTY_SHAPE
            elif leaf == 0x1A7524:
                # This entry keeps the first argument.
                value = shape
            else:
                word = image.u32(leaf + 4)
                if image.u32(leaf) != 0x03E00008 or word >> 16 != 0x2402:
                    raise ValueError(f'field coverage result drift for {shape}/{covered_by}')
                value = word & 0xFFFF
            if value > EMPTY_SHAPE:
                raise ValueError('field coverage shape out of range')
            row.append(value)
        rules.append(tuple(row))
    return tuple(rules)


def native_rules_source(rules):
    rows = ''.join('        {{' + ', '.join(map(str, row)) + '}},\n' for row in rules)
    return ('#pragma once\n#include "at1_field_movement_source.hpp"\n'
            'namespace ps2::at1_field_movement_source {\n'
            'const motion::ClipRules& clip_rules() {\n'
            '    static constexpr motion::ClipRules rules{{\n' + rows +
            '    }};\n    return rules;\n}\n}\n')


def field(plan, data):
    image = retail_image(data)
    membership(plan, image)
    geometry(plan, image)
    tick(plan, image)
    rooms(plan, image)
    plan.assets[COVERAGE] = native_rules_source(coverage_rules(image)).encode()
    plan.include(0x1a3b4c, image.u32(0x1a3b4c), COVERAGE)
    for pc, end, method in (
            (0x1a3b4c, 0x1a4954, 'sweep'), (0x1a4954, 0x1a4bbc, 'strict_terrain_obstacle'),
            (0x1a4cac, 0x1a504c, 'attempt_step'), (0x1a504c, 0x1a5d00, 'classify'),
            (0x1a5d00, 0x1a5e74, 'edge_displacement'), (0x1a64f4, 0x1a6668, 'ramp_join'),
            (0x1b1434, 0x1b14dc, 'wall_covered'), (0x1b268c, 0x1b26f4, 'overlaps_dynamic_volumes')):
        plan.replace(pc, end, image.u32(pc), 'at1_field_movement_source.hpp',
                     'ps2::at1_field_movement_source::' + method, 'cpu')
    for first, end in ((0x1a6f50, 0x1a752c), (0x1a76bc, 0x1a7a7c), (0x1af650, 0x1af7c0),
                       (0x1b1238, 0x1b1434), (0x1b2600, 0x1b268c), (0x1b5f1c, 0x1b6840),
                       (0x1bc278, 0x1bca88), (0x1bcf9c, 0x1bd1f8)):
        plan.retire(first, end, retired='trap')
    header, owner = 'at1_field_collision_source.hpp', 'ps2::at1_field_collision_source::'
    for pc, end, method, args in (
            (0x19f818, 0x19f980, 'point_height', ('constant:1',)),
            (0x19f980, 0x19fac4, 'point_height', ('constant:0',)),
            (0x19fac4, 0x19fba8, 'obstacle', ()), (0x1a6668, 0x1a69a8, 'support', ())):
        plan.replace(pc, end, image.u32(pc), header, owner + method, 'cpu', *args)
    for pc in (0x19e388, 0x19f360):
        plan.before(pc, image.u32(pc), header, owner + 'retire', 'word:4')
    plan.before(0x19f730, image.u32(0x19f730), header, owner + 'publish', 'word:17')


# The candidate loop, the source slot register, and the charge for an empty
# iteration. The actual operation on each selected object remains with its
# existing gameplay consumer.
LOOPS = (
    (0x1AAE40, 16, 7),
    (0x1B0860, 12, 7), (0x1B0928, 12, 7), (0x1B09DC, 17, 8), (0x1B0B6C, 17, 8),
    (0x1B0D34, 17, 8), (0x1B0FE0, 16, 7),
    (0x1B1038, 16, 7), (0x1B10A8, 16, 7), (0x1B1140, 16, 7), (0x1B11D8, 16, 7),
    (0x1B151C, 16, 7), (0x1B15CC, 16, 7), (0x1B1658, 16, 7), (0x1B19B4, 16, 7), (0x1B1A30, 16, 9),
    (0x1B1AB4, 16, 7), (0x1B1B30, 16, 9), (0x1B1FE8, 12, 7), (0x1B2120, 17, 8),
    (0x1B21C0, 13, 7), (0x1B2234, 16, 7), (0x1B28B8, 18, 7),
)
INTERACTION_CELLS = ((0x1B1D94, 28), (0x1B1E0C, 0), (0x1B1EA0, 8), (0x1B1F34, 16))
SCRIPT_VOLUME_QUERIES = (
    (0x1B16E0, 'skip_outside_actor_support', 16, 0x1B1704),
    (0x1B1794, 'skip_outside_event_cell', 17, 0x1B1808),
    (0x1B1884, 'skip_outside_translated_room', 16, 0x1B18AC),
)

# Some original branches put the effective address in a saved register before
# a second lookup. Limit the conversion to those specific loads.
ALIASES = (
    (0x1B0894, 0x1B08D0, 14, 2), (0x1B0950, 0x1B098C, 14, 2),
    (0x1B09DC, 0x1B0A10, 16, 2), (0x1B0A64, 0x1B0ABC, 16, 2),
    (0x1B0B6C, 0x1B0BA4, 16, 2), (0x1B0D34, 0x1B0D90, 16, 4),
    (0x1B1794, 0x1B1808, 16, 2), (0x1B1D94, 0x1B1DE0, 17, 1),
    (0x1B1E0C, 0x1B1E58, 17, 1), (0x1B1EA0, 0x1B1EEC, 17, 1),
    (0x1B1F34, 0x1B1F80, 17, 1), (0x1B1FE8, 0x1B20D4, 11, 2),
    (0x1B2120, 0x1B2184, 16, 2),
)


def membership(plan, image):
    header, owner = 'at1_room_objects_source.hpp', 'ps2::at1_room_objects_source::'
    plan.replace(0x1aedb8, 0x1aedd4, image.u32(0x1aedb8), header, owner + 'reset',
                 'cpu', result='jump:001AEDD4')
    for first, end in ((0x1b0768, 0x1b0818), (0x1b2d50, 0x1b2da8)):
        plan.retire(first, end, retired='trap')
    for first, end, method in ((0x1b0b04, 0x1b0b40, 'clear'), (0x1b2da8, 0x1b2df8, 'publish'),
                               (0x1b23e4, 0x1b2420, 'reverse_lookup')):
        plan.replace(first, end, image.u32(first), header, owner + method, 'cpu')
    for pc, cursor, cost in LOOPS:
        plan.before(pc, image.u32(pc), header, owner + 'skip_empty', 'cpu', f'constant:{cursor:X}',
                    f'constant:{cost:X}', 'pc', result='return_true')
    for pc, offset in INTERACTION_CELLS:
        plan.before(pc, image.u32(pc), header, owner + 'skip_outside_cell', 'cpu',
                    f'constant:{offset:X}', 'pc', result='return_true')
    for pc, query, cursor, done in SCRIPT_VOLUME_QUERIES:
        plan.before(pc, image.u32(pc), header, owner + query, 'cpu', result='return_true')
        plan.before(pc, image.u32(pc), header, owner + 'finished_volume', 'cpu',
                    f'word:{cursor}', result=f'jump_true:{done:08X}')

    def load(pc, method, source):
        word = image.u32(pc)
        plan.instruction(pc, word, header, owner + method, f'word:{source}', result=f'word:{word >> 16 & 31}')

    # Only the authored active-room loops use the 8312-byte base displacement.
    # Movement owns the skipped wall probes, and reverse_lookup owns its scan.
    for first, end in ((0x1aae40, 0x1ab564), (0x1b0818, 0x1b0dcc),
                       (0x1b0fc0, 0x1b1238), (0x1b14dc, 0x1b23e4)):
        for pc in range(first, end, 4):
            word = image.u32(pc)
            if word >> 26 == 35 and word & 0xffff == 8312:
                load(pc, 'slot_from_base', word >> 21 & 31)
    for first, end, base, expected in ALIASES:
        sites = [pc for pc in range(first, end, 4)
                 if image.u32(pc) & 0xffe0ffff == (35 << 26 | base << 21 | 8)]
        if len(sites) != expected:
            raise ValueError(f'active room alias loads changed at {first:08X}')
        for pc in sites:
            load(pc, 'slot_from_alias', base)
    for pc in (0x1b28bc, 0x1b28d0, 0x1b2908, 0x1b294c):
        load(pc, 'slot', 18)
    for pc in (0x1b2904, 0x1b2948, 0x1b2a1c):
        plan.discard(pc, image.u32(pc))


# These registers point to constructed room objects. Descriptors and actors
# also have fields at these displacements, so bind only the selected operands.
EXTENTS = (
    (0x1b8ea0, 0x1b8f18, (4,)),
    (0x1b9650, 0x1b9fd0, (18,)),
    (0x1ba518, 0x1ba734, (4, 18)),
    (0x1ba734, 0x1ba7f4, (18,)),
    (0x1ba858, 0x1bac24, (2, 18, 19)),
    (0x1bac24, 0x1bad5c, (18, 19)),
    (0x1bafec, 0x1bb0fc, (16,)),
    (0x1bb848, 0x1bbb5c, (4,)),  # Field projectile impact against room volumes.
    (0x1bca88, 0x1bcc60, (4,)),
    (0x1bcc60, 0x1bcf9c, (4,)),
    (0x1bd1f8, 0x1bd2ec, (4,)),
    (0x1bd2ec, 0x1bd4d4, (4,)),
    (0x1bd4d4, 0x1bd6ac, (4, 5)),
    (0x1bd6ac, 0x1bd84c, (4,)),
    (0x1bd9c4, 0x1bda10, (4,)),
    (0x1bdb48, 0x1bdc5c, (16,)),
    (0x1bdfd8, 0x1be210, (16,)),
    (0x1be910, 0x1bed44, (19,)),
    (0x1c0848, 0x1c09ac, (19,)),
    (0x1c3798, 0x1c3dec, (16,)),
    (0x1c4098, 0x1c48b4, (16, 17)),
    (0x1c8e94, 0x1c9140, (4,)),
    (0x1c956c, 0x1c9624, (17,)),
    (0x2f00d0, 0x2f02ec, (18,)),
    (0x2f02ec, 0x2f0568, (20,)),
    (0x2f0568, 0x2f0978, (17,)),
)


def geometry(plan, image):
    header = 'at1_room_tick_source.hpp'
    owner, tick = 'ps2::at1_room_geometry::', 'ps2::at1_room_tick_source::'
    planes = {4: 'Left', 8: 'Near', 12: 'Bottom', 16: 'Right', 20: 'Far', 24: 'Top'}
    for first, end, registers in EXTENTS:
        for pc in range(first, end, 4):
            word = image.u32(pc)
            op, base, offset = word >> 26, word >> 21 & 31, word & 0xffff
            if base not in registers or offset not in planes:
                continue
            args = (f'word:{base}', 'symbol:' + owner + 'Plane::' + planes[offset])
            operand = ('floatword:' if op in (49, 57) else 'word:') + str(word >> 16 & 31)
            if op in (35, 49):  # LW / LWC1
                plan.instruction(pc, word, header, owner + 'word', *args, result=operand)
            elif op in (43, 57) and first in (0x1ba518, 0x1ba858):  # SW / SWC1 on moving doors
                plan.instruction(pc, word, header, tick + 'write_extent', *args, operand)
    for pc, obj in ((0x1ba734, 18), (0x1bac20, 18), (0x1bac20, 19)):
        plan.before(pc, image.u32(pc), header, tick + 'publish_extent', f'word:{obj}')

    # The seven-instruction prologue has already run. Preserve the three
    # original resume labels without writing the last plane back to guest RAM.
    plan.replace(0x1b8f34, 0x1b8f8c, image.u32(0x1b8f34), header, owner + 'construct_source',
                 'cpu', 'word:16', 'word:17', result='jump:001B9014', budget=29)
    for first, end in ((0x1b8f8c, 0x1b8fd0), (0x1b8fd0, 0x1b9014)):
        plan.skip(first, end, image.u32(first), 0x1b9014)
    plan.discard(0x1b9014, image.u32(0x1b9014))
    for first, end, method, args in (
            (0x1baee0, 0x1bafb4, 'apply_motion', ()),
            (0x1bd878, 0x1bd8c0, 'translate_extent', ('floatword:20', 'floatword:21', 'floatword:22'))):
        plan.replace(first, end, image.u32(first), header, tick + method, 'cpu', 'word:16', *args,
                     result=f'jump:{end:08X}', budget=(end - first) // 4)

    for first, end, obj, stack in ((0x1c3710, 0x1c378c, 16, 68), (0x1c4010, 0x1c4098, 16, 84),
                                    (0x1c4098, 0x1c4114, 17, 708)):
        plan.replace(first, end, image.u32(first), header, owner + 'snapshot_source',
                     'cpu', f'word:{obj}', f'constant:{stack:X}', 'pc', f'constant:{end:X}',
                     result=f'select:{end:08X}')
    for first, obj, stack in ((0x1c3dec, 16, 68), (0x1c48b4, 16, 84), (0x1c48e4, 17, 708)):
        end = first + 48
        plan.replace(first, end, image.u32(first), header, tick + 'restore_source',
                     'cpu', f'word:{obj}', f'constant:{stack:X}', result=f'jump:{end:08X}', budget=12)


def tick(plan, image):
    header, owner = 'at1_room_tick_source.hpp', 'ps2::at1_room_tick_source::'
    for pc, end, method, targets in (
            (0x1b0dfc, 0x1b0e0c, 'next_update', '001B0E0C,001B0E20'),
            (0x1b0e60, 0x1b0f10, 'next_ambient', '001B0E60,001B0FA0,001B0F9C,001B0F10'),
            (0x1b0f18, 0x1b0f94, 'ambient_candidate', '001B0F10,001B0F94')):
        plan.replace(pc, end, image.u32(pc), header, owner + method, 'cpu', result='select:' + targets)
    for pc, offset in ((0x1b0e14, 56), (0x1b239c, 8)):
        plan.before(pc, image.u32(pc), header, owner + 'changed_after_call', 'cpu', f'constant:{offset:X}')
    for pc, reg in ((0x1b2368, 0), (0x1b2390, 5)):
        plan.before(pc, image.u32(pc), header, owner + 'save_object', 'cpu', 'constant:8', f'word:{reg}')
    for pc, method, target, args in (
            (0x1baec8, 'admit_attachment', 0x1baed0, ()),
            (0x1baed0, 'admit_motion', 0x1baed8, ()),
            (0x1bb0fc, 'admit_visual', 0x1bb2dc, ('doubleword:15',))):
        plan.before(pc, image.u32(pc), header, owner + method, 'cpu', 'word:16', *args,
                    result=f'jump_false:{target:08X}')
    for pc, obj, dirty in (
            (0x1b3678, 19, 0), (0x1bad64, 18, 0), (0x1bad6c, 19, 0), (0x1bfd0c, 19, 0),
            (0x1bfe24, 19, 0), (0x1bfe50, 19, 0), (0x1ba094, 17, 1), (0x1b9fb0, 18, 1), (0x1badc0, 4, 1)):
        plan.before(pc, image.u32(pc), header, owner + 'changed', f'word:{obj}', f'constant:{dirty}')
    # Bind the stores themselves, including the ones in return delay slots.
    for method, sites in (
            ('write_flags', (0x1b08a8, 0x1b08cc, 0x1b0964, 0x1b0988, 0x1b2348, 0x1b2b60,
                             0x1b2b78, 0x1b2cf8, 0x1b2d10, 0x1b36bc, 0x1b9598, 0x1b95f4,
                             0x1bdc28, 0x1bdfd0, 0x1be9b0, 0x1beac4, 0x1bed14, 0x1bff90,
                             0x1bffdc, 0x1c04ec, 0x1c8f5c, 0x1c95f0, 0x1c9708)),
            ('write_ambient_timer', (0x1b8dd8,)),
            ('write_attachment_progress', (0x1cb0e4, 0x1cb0f0, 0x1cb12c, 0x1cb138, 0x1cb238, 0x1cb258, 0x1cb278)),
            ('write_anchor', (0x1c91a8,))):
        for pc in sites:
            word = image.u32(pc)
            offset = (f'constant:{word & 0xffff:X}',) if word >> 26 == 43 else ()
            value = ('doubleword:' if word >> 26 == 63 else 'word:') + str(word >> 16 & 31)
            plan.instruction(pc, word, header, owner + method, f'word:{word >> 21 & 31}', *offset, value)


def rooms(plan, image):
    header, owner = 'at1_field_rooms.hpp', 'ps2::at1_field_rooms::'
    for first, end, method, result, cost in (
            (0x1aed8c, 0x1aedb8, 'reset_source', 'jump:001AEDB8', 4),
            (0x1afbbc, 0x1afbe0, 'reserve_source', 'select:001AFBE0,001AFC14', 0),
            (0x1afbfc, 0x1afc14, 'publish_source', 'jump:001AFC14', 2),
            (0x1b03ac, 0x1b03cc, 'ordered_source', 'select:001B03CC,001B03D4,001B03E4', 0),
            (0x1b0590, 0x1b0768, 'approach_source', 'return', 0)):
        plan.replace(first, end, image.u32(first), header, owner + method, 'cpu',
                     result=result, budget=cost, retired='remove')
    for first, end, subgroup in ((0x1b04cc, 0x1b0528, 0), (0x1b0528, 0x1b0590, 1)):
        plan.replace(first, end, image.u32(first), header, owner + 'activate_source', 'cpu',
                     f'constant:{subgroup}', result='guest_return', budget=9, retired='remove')
    # This service used to call an empty per-room callback.
    plan.skip(0x1afc98, 0x1afce8, image.u32(0x1afc98), 0x1afce8, retired='remove')
    plan.discard(0x1afcec, image.u32(0x1afcec))
    plan.instruction(0x1afbf0, image.u32(0x1afbf0), header, owner + 'retain_source', 'cpu')
    for pc in (0x1afc50, 0x1afd88):
        plan.instruction(pc, image.u32(pc), header, owner + 'room_address', 'word:17', result='word:16')
    for pc in (0x1afc54, 0x1afc6c):
        plan.instruction(pc, image.u32(pc), header, owner + 'release_argument', 'cpu')
    for pc in (0x1afc48, 0x1afc4c, 0x1afc7c, 0x1b8924, 0x1b895c):
        plan.discard(pc, image.u32(pc))
    plan.before(0x1afc60, image.u32(0x1afc60), header, owner + 'retire_source', 'word:17')
    plan.before(0x1afc84, image.u32(0x1afc84), header, owner + 'clear_source')
    plan.instruction(0x1afc74, image.u32(0x1afc74), header, owner + 'more_rooms', 'word:17', result='word:15')
    for pc in (0x1b8920, 0x1b8958):
        plan.instruction(pc, image.u32(pc), header, owner + 'visibility_mask', 'word:4', result='word:15')

    header, owner = 'at1_qmap_material.hpp', 'ps2::at1_qmap_material::'
    for pc, visit, depth, target in ((0x160e28, 0x160e3c, 1, 0x160e50), (0x160e88, 0x160ea0, 0, 0x160ee8)):
        plan.instruction(pc, image.u32(pc), header, owner + 'first_rejected',
                         'word:5', f'constant:{depth}', 'word:4', result='word:16')
        plan.before(visit, image.u32(visit), header, owner + 'visit_hidden', 'cpu',
                    f'constant:{depth}', result=f'jump_true:{target:08X}')
    for pc in (0x160e50, 0x160ec8, 0x160ee4):
        plan.instruction(pc, image.u32(pc), header, owner + 'next_rejected', 'word:16', result='word:16')

    header, owner = 'at1_scene_lists.hpp', 'ps2::at1_scene_lists::stage_environment::'
    plan.before(0x1dc27c, image.u32(0x1dc27c), header, owner + 'retire_source', 'word:4')
    plan.before(0x1dcc88, image.u32(0x1dcc88), header, owner + 'publish_source', 'word:22')
    for pc in (0x1dd914, 0x1ddb58):
        plan.instruction(pc, image.u32(pc), header, owner + 'layer_count', 'word:17', result='word:15')
    for pc in range(0x1dd95c, 0x1dd96c, 4):
        plan.discard(pc, image.u32(pc))
    plan.instruction(0x1dd96c, image.u32(0x1dd96c), header, owner + 'depth_switch',
                     'word:17', 'word:16', result='floatword:1')
