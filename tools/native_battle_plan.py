"""Retail encounter lifetimes, target selection and action continuations."""
from native_service_plan import instruction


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
