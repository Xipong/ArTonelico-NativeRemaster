"""Resource execution boundaries in the authenticated retail instruction stream."""
import struct

from aot_stage import ELF_VMA_BIAS, sha


def resource(plan, image):
    from native_battle_plan import battle
    from native_field_plan import field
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

    event_waits(plan, image)
    campaign(plan, image)
    archives(plan, image)
    resource_graphics(plan, image)
    field(plan, image)
    battle(plan, image)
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


def campaign(plan, image):
    word = lambda pc: struct.unpack_from('<I', image, pc - ELF_VMA_BIAS)[0]
    header, owner = 'at1_campaign_source.hpp', 'ps2::at1_campaign_source::'
    # After the enabled check and kind load, use the same inactive return
    # before either the interaction prompt or a held Confirm can win.
    plan.before(0x1bdff0, word(0x1bdff0), header, owner + 'memorial_pending', 'word:16',
                result='jump_true:001BE73C', when=(14, 397))
    plan.before(0x1963f4, word(0x1963f4), header, owner + 'require_misha', 'cpu',
                result='jump_true:00186C88')
    plan.load(0x196e6c, word(0x196e6c), header, owner + 'school_condition', 'loaded', 'word:15')
    plan.load(0x1964e0, word(0x1964e0), header, owner + 'event_completion', 'loaded', 'word:14', 'word:10')
    plan.load(0x197b70, word(0x197b70), header, owner + 'install_priority', 'loaded', 'word:11', 'word:15')
    plan.replace(0x2edc10, 0x2edc34, word(0x2edc10), header, owner + 'remember_talk', 'word:16',
                 result='jump:002EDC34', budget=9)
    for pc in (0x2dd2f8, 0x2e3604):
        plan.instruction(pc, word(pc), 'at1_leaf_wallet.hpp', 'ps2::at1_leaf_wallet::after_delta',
                         'word:14', 'word:15', result='word:15')
    plan.branch(0x186500, word(0x186500), header, owner + 'inactive_crystal', 'word:2', 'word:21')
    plan.before(0x186628, word(0x186628), header, owner + 'limit_defense_loss', 'cpu')
    plan.before(0x1e3c00, word(0x1e3c00), header, owner + 'already_rewarded', 'cpu',
                result='jump_true:001E3C38')


def packed_index(image):
    # The first occurrence of a name wins in the retail directory, including
    # members repeated in different FP packs. Keep only its ABI addresses.
    members = {}
    for pack in range(671):
        descriptor = 0x409da8 + 12 * pack
        table, count = image.u32(descriptor + 4), image.u32(descriptor + 8)
        for ordinal in range(count):
            row = table + 12 * ordinal
            name = image.u32(row)
            key = image.cstring(name, 64)[:-1]
            if key.endswith(b'.gz'):
                raise ValueError('unexpected gzip member in the bound retail FP directory')
            members.setdefault(key, (name, row, pack))
    for index in range(2805):
        if image.cstring(image.u32(0x3e6d88 + 12 * index), 64)[:-1].endswith(b'.gz'):
            raise ValueError('unexpected gzip member in the bound retail root directory')
    rows = ''.join(f'    {{0x{name:X}, 0x{row:X}, {pack}}},\n'
                   for _, (name, row, pack) in sorted(members.items()))
    return ('#pragma once\n#include "at1_archive_io.hpp"\n'
            'namespace ps2::at1_archive_io {\ninline constexpr PackedMember packed_members[] = {\n'
            + rows + '};\n}\n').encode()


def archives(plan, image):
    from game_source_bindings import ElfImage
    word = lambda pc: struct.unpack_from('<I', image, pc - ELF_VMA_BIAS)[0]
    plan.assets['at1_pack_members.hpp'] = packed_index(ElfImage(image))
    header, owner = 'at1_archive_io.hpp', 'ps2::at1_archive_io::'
    for first, last in ((0x102298, 0x102388), (0x102398, 0x1023d4), (0x1023e4, 0x1024b0)):
        plan.retire(first, last)
    plan.assets['at1_resource_binding.hpp'] = (b'#pragma once\n#include "at1_pack_members.hpp"\n'
                                                b'#include "at1_native_resources.hpp"\n')
    for pc in (0x1022d0, 0x1022dc, 0x102334, 0x10233c, 0x10234c,
               0x102358, 0x102398, 0x1023a4, 0x1023e4, 0x1023f0, 0x102400,
               0x102410, 0x102488, 0x102490, 0x1024a0):
        plan.alias(pc, word(pc), 0x1022c0)
    for pc in (0x102298, 0x1022c0):
        plan.entry(pc, word(pc), 'at1_resource_binding.hpp', 'ps2::at1_native_resources::load_source',
                   'cpu', 'pc', 'symbol:' + owner + 'packed_members', 'call:00100388:0010243C',
                   'call:0010257C:00102388', 'call:0010257C:001023D4',
                   'call:0010257C:001024B0', 'call:0010257C:001024D8',
                   result='select:0010243C,00102388,001023D4,001024B0,001024D8')
    plan.entry(0x10243c, word(0x10243c), 'at1_native_resources.hpp',
               'ps2::at1_native_resources::finish_source', 'cpu', result='jump:001024D8')
    plan.retire(0x102684, 0x10271c)
    plan.entry(0x102684, word(0x102684), 'at1_pack_members.hpp', owner + 'lookup_packed',
               'cpu', 'symbol:' + owner + 'packed_members', 'word:4', 'word:5',
               result='guest_return', budget=14)
    for pc in (0x1026c8, 0x1026dc, 0x1026e8):
        plan.entry(pc, word(pc), 'at1_pack_members.hpp', owner + 'lookup_packed',
                   'cpu', 'symbol:' + owner + 'packed_members', 'word:20', 'word:23', result='jump:0010271C')
    plan.replace(0x102610, 0x102684, word(0x102610), header, owner + 'lookup', 'cpu', retired='remove')
    plan.replace(0x102a70, 0x102bd0, word(0x102a70), header, owner + 'transfer_source',
                 'cpu', 'call:001054D0:00102A88', result='select:00102BD0,00102BE4,00102A88', retired='remove')
    plan.entry(0x102a88, word(0x102a88), header, owner + 'transfer', 'cpu', result='jump:00102BE4')
    for first, last in ((0x102c0c, 0x102ef8), (0x10301c, 0x103774)):
        plan.retire(first, last)
    plan.before(0x1028d0, word(0x1028d0), header, owner + 'poll_source', 'cpu', result='jump_true:00102930')
    for pc in (0x102944, 0x1029f0, 0x102978, 0x1029bc):
        plan.before(pc, word(pc), header, owner + 'wait')
    for pc in (0x1027d4, 0x10288c):
        plan.instruction(pc, word(pc), header, owner + 'busy_source', result='word:15')
    plan.retire(0x195d28, 0x195d74)
    plan.entry(0x195d4c, word(0x195d4c), 'at1_event_script.hpp', 'ps2::at1_event::size', 'cpu')
    plan.replace(0x195d88, 0x196014, word(0x195d88), 'at1_event_script.hpp', 'ps2::at1_event::load_source',
                 'cpu', result='select:00196014,00196018', retired='remove', budget=6)
