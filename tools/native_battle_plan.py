"""Retail encounter lifetimes, target selection and action continuations."""
from aot_stage import retail_instruction as instruction


def battle(plan, image):
    word = lambda pc: instruction(image, pc)
    header, owner = 'at1_battle_targets_source.hpp', 'ps2::at1_battle_targets::'
    plan.before(0x1cde14, word(0x1cde14), header, owner + 'start_encounter', 'word:2')
    plan.before(0x1ce6b4, word(0x1ce6b4), header, owner + 'end_encounter')
    for pc, reg in ((0x1d3674, 15), (0x1d3700, 5)):
        plan.instruction(pc, word(pc), header, owner + 'assign_combatant_id', 'word:4', f'word:{reg}')
    plan.before(0x1e16dc, word(0x1e16dc), header, owner + 'remember_action', 'cpu')
    plan.before(0x1e192c, word(0x1e192c), header, owner + 'resume_action', 'cpu', result='jump_false:001E1998')
    plan.instruction(0x1e193c, word(0x1e193c), header, owner + 'target_side', 'word:21', result='word:14')
    plan.before(0x213e60, word(0x213e60), header, owner + 'retain_source', 'cpu')
    plan.instruction(0x213f74, word(0x213f74), header, owner + 'final_effect_source', 'cpu')
    plan.discard(0x213f7c, word(0x213f7c))
    for pc, actor, lane, absent in (
            (0x213ce0, 19, 17, 0x213f24), (0x214b38, 19, 18, 0x214b50),
            (0x215170, 18, 19, 0x215214), (0x2161d4, 18, 19, 0x21643c), (0x2161f4, 18, 19, 0x21643c)):
        plan.before(pc, word(pc), header, owner + 'reacquire', 'cpu', f'constant:{actor:X}',
                    f'word:{lane}', f'constant:{int(pc == 0x215170)}', result=f'jump_false:{absent:08X}')

    plan.retire(0x1e1a54, 0x1e2228)
    plan.retire(0x1e2448, 0x1e2704)
    for pc, method, args in (
            (0x1e1a54, 'clear', ('word:4',)), (0x1e1ae8, 'clear_committed', ('word:4',)),
            (0x1e1b18, 'advance', ('cpu',)), (0x1e1b5c, 'current', ('cpu', 'word:5')),
            (0x1e2214, 'selected', ('cpu',)), (0x1e2448, 'append', ('word:4', 'word:5')),
            (0x1e2468, 'first', ('cpu',)), (0x1e2470, 'choose_random', ('word:4', 'doubleword:5')),
            (0x1e2594, 'current', ('cpu', 'constant:6')), (0x1e25b0, 'mode', ('cpu',)),
            (0x1e2630, 'team', ('cpu',)), (0x1e268c, 'focus', ('word:4', 'word:5'))):
        plan.entry(pc, word(pc), header, owner + method, *args, result='guest_return')
    for pc in (0x1e2294, 0x1e22e8, 0x1e2334, 0x1e2388, 0x1e23dc, 0x1dfe2c, 0x1dfe38, 0x2f6004):
        op = word(pc)
        offset = 0x4e70 if op & 0xffff >= 0x4e70 else 0
        action = 'available' if (op & 0xffff) - offset == 84 else 'count'
        plan.instruction(pc, op, header, owner + action, f'word:{op >> 21 & 31}',
                         f'constant:{offset:X}', result='word:15')
    for pc, base, cursor in ((0x1e2314, 17, 18), (0x1e232c, 17, 18), (0x1e23b4, 18, 17)):
        plan.instruction(pc, word(pc), header, owner + 'committed', f'word:{base}', f'word:{cursor}',
                         result=f'word:{word(pc) >> 16 & 31}')
    for pc, end, axis, forward in (
            (0x1e2784, 0x1e27d0, 'descending_z', 0), (0x1e2804, 0x1e285c, 'descending_z', 1),
            (0x1e2890, 0x1e28dc, 'ascending_x', 0), (0x1e2914, 0x1e2970, 'ascending_x', 1)):
        fallback = end if end != 0x1e2970 else 0
        targets = '001E2970,001E297C' + (f',{fallback:08X}' if fallback else '')
        plan.replace(pc, end, word(pc), header, owner + 'move_source', 'cpu', 'symbol:' + owner + 'Order::' + axis,
                     f'constant:{forward}', f'constant:{fallback:X}', result='select:' + targets, retired='remove', budget=4)
    for pc, args in ((0x1d136c, ('word:16', 'word:5', 'word:17')), (0x2f6538, ()),
                     (0x301570, ('word:4', 'word:17', 'word:19')), (0x30531c, ('word:4', 'word:2', 'word:19'))):
        method = 'build_source' if args else 'build_referenced'
        plan.replace(pc, pc + 8, word(pc), header, owner + method, 'cpu', *args, result=f'jump:{pc + 8:08X}', budget=2)

    initiative(plan, word)


def initiative(plan, word):
    header, owner = 'at1_battle_admission_source.hpp', 'ps2::at1_battle_initiative::'

    def span(pc, end, service, *args, target=None, select=None, budget=0):
        result = 'select:' + select if select else f'jump:{target or end:08X}'
        plan.replace(pc, end, word(pc), header, owner + service, *args,
                     result=result, budget=budget, retired='remove')

    for pc, end, interrupt in ((0x190560, 0x190598, 0), (0x190c30, 0x190c70, 1)):
        span(pc, end, 'script_flag', 'cpu', f'constant:{interrupt}', target=0x191360, budget=6)

    # Retain each conditional guard and its delay slot. Only the flag read
    # or write itself moves from the old reservation to the encounter.
    for pc, end, service, reg, enabled in (
            (0x1ce254, 0x1ce26c, 'show_initiative', 18, 1), (0x1d2fe4, 0x1d2ff8, 'song', 14, 1),
            (0x1d5398, 0x1d53b4, 'song', 13, 0), (0x21625c, 0x216274, 'song', 14, 1),
            (0x300fa0, 0x300fbc, 'allow', 13, 0), (0x301254, 0x30126c, 'allow', 14, 1)):
        plan.instruction(pc, word(pc), header, owner + service, f'word:{reg}', f'constant:{enabled}')
        for at in range(pc + 4, end, 4):
            plan.discard(at, word(at))
    plan.discard(0x1d2ffc, word(0x1d2ffc))
    for pc in (0x1dfb18, 0x1e10c8, 0x1e1154):
        plan.instruction(pc, word(pc), header, owner + 'singing', 'word:14', result='word:15')
        for at in range(pc + 4, pc + 20, 4):
            plan.discard(at, word(at))

    span(0x1e6a00, 0x1e6a5c, 'start_admission', 'word:16', budget=1)
    plan.retire(0x1e6a6c, 0x1e6a98)
    span(0x1e6ab0, 0x1e6ae4, 'reset', 'word:17')
    span(0x1e6b4c, 0x1e6cb4, 'advance_icons', 'word:4')
    plan.instruction(0x1e6d04, word(0x1e6d04), header, owner + 'visible', 'word:5', result='word:15')
    plan.discard(0x1e6d08, word(0x1e6d08))
    span(0x1e6d28, 0x1e6d50, 'first_icon', 'cpu')
    span(0x1e6d50, 0x1e6df8, 'draw_icon', 'cpu', select='001E6E44,001E6DF8,001E6E28')
    plan.skip(0x1e6e00, 0x1e6e28, word(0x1e6e00), 0x1e6e30, retired='remove')
    span(0x1e6e30, 0x1e6e44, 'next_icon', 'cpu', select='001E6D50,001E6E44')
    span(0x1e6e54, 0x1e6e98, 'prompt', 'word:16', select='001E6E98,001E6EB0')

    # Preserve the portrait JAL, the frame observer and the backwards
    # scheduler edge, including the controller-owned abort path.
    plan.discard(0x1e75e4, word(0x1e75e4))
    span(0x1e7614, 0x1e7660, 'portrait', 'cpu', select='001E7660,001E768C')
    plan.instruction(0x1e7660, word(0x1e7660), header, owner + 'remember_interrupt', 'cpu')
    span(0x1e766c, 0x1e768c, 'schedule_interrupt', 'word:17', 'doubleword:16', 'word:2')
    span(0x1e768c, 0x1e7698, 'finish_admission', 'word:17')
    span(0x1e7698, 0x1e76c8, 'admit_turn', 'word:17', select='001E76F8,001E76C8')

    for lo, hi in ((0x1e6edc, 0x1e7598), (0x1e7710, 0x1e7a7c), (0x1e7a84, 0x1e7ddc)):
        plan.retire(lo, hi)
    for pc, method, *args in (
            (0x1e6f20, 'insert'), (0x1e7050, 'remove', 'cpu', 'constant:0'),
            (0x1e70f4, 'remove', 'cpu', 'constant:1'), (0x1e720c, 'rename'),
            (0x1e74e0, 'choose_ready', 'word:4'), (0x1e74f8, 'tick', 'word:4'),
            (0x1e7588, 'get_actor'), (0x1e7590, 'force'), (0x1e7710, 'setup_order', 'word:4'),
            (0x1e7934, 'retime', 'cpu', 'constant:0'), (0x1e799c, 'retime', 'cpu', 'constant:1'),
            (0x1e7a0c, 'get_time'), (0x1e7a84, 'observe'), (0x1e7b18, 'complete'), (0x1e7b58, 'actions'),
            (0x1e7b98, 'place', 'cpu', 'constant:1'), (0x1e7bf4, 'place', 'cpu', 'constant:0'),
            (0x1e7c4c, 'start_forced_icon', 'word:4'), (0x1e7c6c, 'preview'), (0x1e7d68, 'mark'),
            (0x1e7da4, 'clear_marks', 'word:4')):
        plan.entry(pc, word(pc), header, owner + method, *(args or ['cpu']), result='guest_return', budget=2)
