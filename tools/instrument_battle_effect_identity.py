"""Keep the identities admitted by action and effect owners across roster mutation."""
from instrument_field_rooms import replace_once
from instrument_scene_units import block, sha

OWNER = 'ps2::at1_battle_targets::'
SPANS = {
    'unit_0034.cpp': (
        (0x1d35dc, 0x1d368c, '454a23411ba48d24b39e12c75122d093c202bdd97f2e2edbd21487cb33370779', 'cf9d581a016cf49421703162381579a1f9eb4ddca822253679ece346ccd22b2a'),
        (0x1d368c, 0x1d3710, '9e64e9b11fa1c8c4da75afd1cf7bd7e8adbdf3205d1d6a3f525155d002df6e79', '3463957e77151c8cf03368c0be39afff9e5b1653da17fa8c2316f1f42ee2c35e'),
    ),
    'unit_0038.cpp': (
        (0x1e15fc, 0x1e19cc, '7f312be9bf0a747195d9c9143d22778b65cb81fd53fbf93ece135b24ab86f4c2', 'aabfd70cba2a5216a1fbc892043d4e0911381dffeb8a2d4bfe1e80c4071e2d53'),
    ),
    'unit_0044.cpp': (
        (0x213c18, 0x213fd8, '5b03d13bea81770e20c1dae13ac1ca2fe1517b9dc93f9171cb96f8e78771facf', 'b608c20b3708efb2775b0dbce16b6bf34559a6076bbaef0691f43755a62ed640'),
    ),
    'unit_0045.cpp': (
        (0x214ab8, 0x214b7c, 'cd53c9772abd5e0177122aacb20a44640a8880888e142081cdd749c7802e520c', 'd3e5db6ed874b33e9446bfc1fe062d37322e096b3819ca29f0f9dfb395190c23'),
        (0x214f2c, 0x21523c, 'cbef375e10c2a96b28d5f374914f8bc09d4106033229df9a853ecade25708da9', 'ab445d8598fe65f03699993c2fba1e2e4c284333c39e612c0565e1d22ffbbbc3'),
        (0x2161c4, 0x21620c, '646845d57d364824f25c4134b8a34a4373403375e9cf579c2b460ade4dc50372', 'f0ba57d7ccec1a5f816a5d3d08fde8f6697fa4c23799e904605169c0bb94ee22'),
    ),
}


def verify(files, image):
    for unit, spans in SPANS.items():
        source = files[unit].decode()
        for lo, hi, aot, elf in spans:
            if sha(block(source, lo, hi).encode()) != aot or sha(image.read(lo, hi-lo)) != elf:
                raise ValueError(f'battle effect identity drift at {lo:#x}')


def after_label(source, pc, operations):
    label = f'L_{pc:08X}:\n'
    return replace_once(source, label, label + operations)


def instrument(source, unit):
    if unit == 'unit_0034.cpp':
        # Both successful ID assignments are used: allocator-chosen and
        # explicitly authored. Reassigning the same live ID is a no-op.
        for lo, hi, reg in ((0x1d35dc, 0x1d368c, 15), (0x1d368c, 0x1d3710, 5)):
            original = block(source, lo, hi)
            write = f'st32((c.r[4].w[0] + 36u), c.r[{reg}].w[0]);'
            source = replace_once(source, original, replace_once(original, write,
                    f'{OWNER}assign_combatant_id(c.r[4].w[0], c.r[{reg}].w[0]);'))
    elif unit == 'unit_0038.cpp':
        # s20 is the retail -1 sentinel until the action passes admission.
        # It is unused thereafter. s21 is retained only for a target side
        # check when recording the finishing blow.
        source = after_label(source, 0x1e16dc, f"""    set32(c.r[20], ld32(c.r[18].w[0] + 36u));
    c.r[20].w[1] = {OWNER}effect_incarnation(c.r[19].w[0], c.r[20].w[0]);
    if (c.r[21].w[0]) set32(c.r[21], 1u + (ld32(c.r[21].w[0] + 32u) == 1));
""")
        source = after_label(source, 0x1e192c, f"""    if (c.r[20].sw[0] < 0) {{
        // A checkpoint inside a pre-fix action still holds the retail sentinel.
        c.r[20].sd[0] = ps2::at1_battle_initiative::encounter.acting(c.r[19].w[0]);
    }}
    if (c.r[20].w[1] && c.r[20].w[1] != {OWNER}effect_incarnation(
            c.r[19].w[0], c.r[20].w[0])) goto L_001E1998;
    set32(c.r[18], {OWNER}current_actor(c.r[19].w[0], c.r[20].sw[0], c.r[18].w[0]));
    if (!c.r[18].w[0]) goto L_001E1998;
    set32(c.r[15], ld32(c.r[18].w[0] + 32u));
""")
        check = block(source, 0x1e192c, 0x1e1974)
        source = replace_once(source, check, replace_once(check, 'ld32((c.r[21].w[0] + 32u))',
                              'c.r[21].w[0] <= 2 ? c.r[21].w[0] - 1u : ld32(c.r[21].w[0] + 32u)'))
    elif unit == 'unit_0044.cpp':
        source = after_label(source, 0x213ce0, f'''    set32(c.r[19], {OWNER}effect_recipient(c.r[17].w[0], c.r[19].w[0]));
    if (!c.r[19].w[0]) goto L_00213F24;
''')
        source = after_label(source, 0x213e60,
                f'    if (c.r[23].w[0]) c.r[23].d[0] = {OWNER}retain_effect_source(c.r[23].w[0]);\n')
        final = block(source, 0x213f28, 0x213f80)
        load_kind = '    c.r[6].sd[0] = static_cast<std::int16_t>(ld16((c.r[23].w[0] + 598u)));'
        final2 = replace_once(final, load_kind, f'    {OWNER}final_effect_source(c);')
        final2 = replace_once(final2, 'set32(c.r[5], ld32((c.r[23].w[0] + 32u)));  ', '')
        source = replace_once(source, final, final2)
    elif unit == 'unit_0045.cpp':
        # Each level retains the row but the nested effect can remove a
        # combatant. Reacquire its recipient before the next command or use.
        for pc, actor, lane, absent in (
            (0x214b38, 19, 18, 'goto L_00214B50;'),
            (0x215170, 18, 19, '{ c.r[2].d[0] = c.r[20].d[0]; goto L_00215214; }'),
            (0x2161d4, 18, 19, 'goto L_0021643C;'),
            (0x2161f4, 18, 19, 'goto L_0021643C;'),
        ):
            source = after_label(source, pc,
                    f'    set32(c.r[{actor}], {OWNER}effect_recipient(c.r[{lane}].w[0], c.r[{actor}].w[0]));\n'
                    f'    if (!c.r[{actor}].w[0]) {absent}\n')
    else:
        raise ValueError(f'unknown battle effect identity unit: {unit}')
    return '#include "at1_battle_targets_source.hpp"\n' + source
