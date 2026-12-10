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
