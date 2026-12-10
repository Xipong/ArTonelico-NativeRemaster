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
    for first, end in ((0x1aae40, 0x1ab564), (0x1b0818, 0x1b1238), (0x1b14dc, 0x1b23e4)):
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
