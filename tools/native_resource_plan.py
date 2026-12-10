"""Resource execution boundaries in the authenticated retail instruction stream."""
import struct

from aot_stage import ELF_VMA_BIAS, sha


def resource(plan, image):
    from native_graphics_plan import resource_graphics
    from native_field_plan import field
    previous_assets = set(plan.assets)
    word = lambda pc: struct.unpack_from('<I', image, pc - ELF_VMA_BIAS)[0]
    for first, end, owner, method, entries in (
            (0x3d7064, 0x3d71a0, 'at1_native_strings', 'length', (
                (0x3d7064, 'Entry'), (0x3d70dc, 'Vector'),
                (0x3d7158, 'Word'), (0x3d7178, 'Byte'))),
            (0x3d5b7c, 0x3d5c40, 'at1_native_memory', 'fill', (
                (0x3d5b7c, 'Entry'), (0x3d5bb8, 'Vectors'),
                (0x3d5bdc, 'WordStored'), (0x3d5c18, 'Bytes')))):
        plan.retire(first, end)
        for pc, continuation in entries:
            plan.entry(pc, word(pc), owner + '.hpp', f'ps2::{owner}::{method}',
                       'cpu', f'symbol:ps2::{owner}::Continuation::{continuation}')

    plan.retire(0x1037f0, 0x10396c)
    plan.retire(0x10397c, 0x1039ac, retired='trap')
    for pc, continuation in ((0x1037f0, 'Token'), (0x1038c8, 'LiteralRun'),
                             (0x103900, 'FillRun'), (0x103904, 'FillStored'),
                             (0x10394c, 'ReferenceRun')):
        plan.entry(pc, word(pc), 'at1_native_lzr.hpp', 'ps2::at1_native_lzr::run',
                   'cpu', 'symbol:ps2::at1_native_lzr::Continuation::' + continuation,
                   result='select:001039AC,0010396C')
    plan.before(0x103a4c, word(0x103a4c), 'at1_native_lzr.hpp',
                'ps2::at1_native_lzr::allocation_failed', 'word:2', result='jump_true:00103AAC')

    for first, end, method, entries in (
            (0x194fd0, 0x195040, 'substitute_variables', (0x194fd0,)),
            (0x195040, 0x195104, 'link_labels', (0x195040,)),
            (0x195104, 0x1952ec, 'run', (0x195104, 0x1951a0)),
            (0x1953a4, 0x195440, 'run', (0x1953a4,))):
        plan.retire(first, end)
        for pc in entries:
            arguments = ('cpu', 'pc', 'depth') if method == 'run' else ('cpu',)
            plan.entry(pc, word(pc), 'at1_event_vm.hpp', 'ps2::at1_event_vm::' + method, *arguments)
    resource_graphics(plan, image)
    event_waits(plan, image)
    field(plan, image)
    return {'assets': {name: sha(body) for name, body in plan.assets.items() if name not in previous_assets}}


def event_waits(plan, image):
    word = lambda pc: struct.unpack_from('<I', image, pc - ELF_VMA_BIAS)[0]
    header, owner = 'at1_event_vm.hpp', 'ps2::at1_event_vm::'
    plan.replace(0x1b447c, 0x1b44d8, word(0x1b447c), header, owner + 'actor_motion_pending',
                 'cpu', result='guest_return')
    for first, end in ((0x18c110, 0x18c428), (0x194b94, 0x194bb8), (0x1988bc, 0x1988cc)):
        plan.retire(first, end, retired='trap')
    for first, end, layer in ((0x18b970, 0x18b97c, 'background'),
                              (0x18bb1c, 0x18bb24, 'world'), (0x18bd00, 0x18bd0c, 'foreground')):
        plan.replace(first, end, word(first), header, owner + 'apply_overlay',
                     'cpu', 'word:18', 'symbol:' + owner + 'OverlayLayer::' + layer, result=f'jump:{end:08X}')
    plan.retire(0x191fa0, 0x1920a0, retired='trap')
    for pc, layer, colored in ((0x191fa0, 'world', False), (0x191fd8, 'foreground', False),
                               (0x192010, 'foreground', True), (0x192018, 'background', False),
                               (0x19206c, 'background', True), (0x192074, 'world', True)):
        target = 0x194f88 if colored else 0x194ee0
        plan.entry(pc, word(pc), header, owner + 'start_source_overlay', 'cpu',
                   'symbol:' + owner + 'OverlayLayer::' + layer, f'constant:{int(colored)}',
                   result=f'select:{target:08X}')
    # The source prefix already charges 13 instructions. The former first JAL
    # debit plus the three retired fade initializers account for the other 72.
    plan.skip(0x1954d8, 0x1954f0, word(0x1954d8), 0x1954f0, budget=72)
    plan.replace(0x19553c, 0x195544, word(0x19553c), header, owner + 'begin_source_context',
                 'word:17', result='jump:00195544', budget=2)
    plan.before(0x1959dc, word(0x1959dc), header, owner + 'end_context', 'word:4')
    for pc, busy in ((0x19870c, 0), (0x19875c, 0), (0x1987c0, 1), (0x198838, 0)):
        plan.instruction(pc, word(pc), header, owner + 'set_field_mode', f'constant:{busy}')
    for pc, context, value in ((0x190438, 17, 2), (0x19248c, 18, 15), (0x194760, 18, 2),
                               (0x194d4c, 18, 15), (0x195b18, 16, 18), (0x195bbc, 16, 18),
                               (0x196150, 30, 0)):
        plan.instruction(pc, word(pc), header, owner + 'set_branch_selector', f'word:{context}', f'word:{value}')
    for pc, end, method, result, arguments in (
            (0x1925ec, 0x1925f8, 'label_target', 4, ('word:18', 'word:15')),
            (0x194660, 0x194670, 'label_target', 15, ('word:18', 'word:2', 'word:15')),
            (0x1946b0, 0x1946c4, 'branch_label', 2, ('word:18', 'word:15'))):
        plan.instruction(pc, word(pc), header, owner + method, *arguments, result=f'word:{result}')
        plan.skip(pc + 4, end, word(pc + 4), end, budget=(end - pc - 4) // 4)
