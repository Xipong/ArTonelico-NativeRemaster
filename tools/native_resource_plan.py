"""Resource execution boundaries in the authenticated retail instruction stream."""
import struct

from aot_stage import ELF_VMA_BIAS, sha


def resource(plan, image):
    from native_graphics_plan import resource_graphics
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
    return {'assets': {name: sha(body) for name, body in plan.assets.items() if name not in previous_assets}}
