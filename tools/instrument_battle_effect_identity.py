"""Keep the identities admitted by action and effect owners across roster mutation."""
from aot_stage import source_block as block, replace_once

OWNER = 'ps2::at1_battle_targets::'
UNITS = ('unit_0034.cpp', 'unit_0038.cpp', 'unit_0044.cpp', 'unit_0045.cpp')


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
