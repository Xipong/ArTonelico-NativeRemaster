"""Native device ownership at the original guest call and continuation ABI."""
import struct

from aot_stage import ELF_VMA_BIAS


def instruction(image, pc):
    return struct.unpack_from('<I', image, pc - ELF_VMA_BIAS)[0]


def controller(plan, image):
    header, owner = 'at1_native_controller.hpp', 'ps2::at1_native_controller::'
    def entry(pc, method, *args):
        plan.entry(pc, instruction(image, pc), header, owner + method, 'cpu', *args)

    plan.retire(0x107e4c, 0x107fb8)
    entry(0x107e4c, 'tick', 'call:00107FB8:00107F7C', 'call:00108108:00107F44', 'call:0010884C:00107F4C')
    entry(0x107f44, 'finish_sample', 'call:0010884C:00107F4C')
    for pc in (0x107f4c, 0x107f7c):
        entry(pc, 'finish_tick')
    for first, last, method in ((0x107fd4, 0x10808c, 'open'), (0x10808c, 0x108108, 'close')):
        plan.replace(first, last, instruction(image, first), header, owner + method, 'cpu', retired='remove')
    for first, last in ((0x108714, 0x108734), (0x108820, 0x108840), (0x1088e0, 0x108900)):
        plan.replace(first, last, instruction(image, first), header, owner + 'complete_motor_request', 'cpu',
                     result=f'jump:{last:08X}', retired='remove', budget=8)
    plan.before(0x108c30, instruction(image, 0x108c30), header, owner + 'omit_controller_module',
                'cpu', result='return', when=(4, 3))


def card(plan, image):
    header, owner = 'at1_card_service.hpp', 'ps2::at1_card_service::'
    for first, last, method in (
            (0x351058, 0x351200, 'start'), (0x351200, 0x3512d8, 'stop'),
            (0x3512d8, 0x351368, 'open'), (0x351368, 0x3513e8, 'close'),
            (0x351508, 0x3515b8, 'format'), (0x3515b8, 0x351668, 'unformat'),
            (0x351668, 0x351728, 'info'), (0x351728, 0x351828, 'stat'),
            (0x3519f8, 0x351b18, 'read'), (0x351b18, 0x351c38, 'write'),
            (0x351d58, 0x351e50, 'create'), (0x351e50, 0x351f38, 'erase'),
            (0x351f38, 0x352068, 'list'), (0x352068, 0x352160, 'mkdir'),
            (0x352260, 0x352360, 'set_mode'), (0x3527c8, 0x352870, 'poll')):
        arguments = ('cpu',)
        if method not in ('start', 'stop', 'open', 'close', 'poll'):
            arguments += ('symbol:' + owner + 'Operation::' + method,)
            method = 'submit'
        plan.replace(first, last, instruction(image, first), header, owner + method, *arguments, retired='remove')
    plan.before(0x108c30, instruction(image, 0x108c30), header, owner + 'omit_module',
                'cpu', result='return', when=(4, 4))


def movie_file(plan, image):
    header, owner = 'at1_movie_file.hpp', 'ps2::at1_movie_file::'
    def entry(pc, method):
        plan.entry(pc, instruction(image, pc), header, owner + method, 'cpu')
    def before(pc, method, *args, result='continue'):
        plan.before(pc, instruction(image, pc), header, owner + method, *args, result=result)

    for first, last, method in (
            (0x101a50, 0x101acc, 'require_game'), (0x3b3658, 0x3b36e0, 'exists'),
            (0x3b36e0, 0x3b37d8, 'size'), (0x3b37f8, 0x3b3970, 'open_source'),
            (0x3b4908, 0x3b4a88, 'no_catalog')):
        plan.replace(first, last, instruction(image, first), header, owner + method, 'cpu', retired='remove')
    entry(0x101a94, 'require_game')
    plan.retire(0x3b3e08, 0x3b3fb8)
    entry(0x3b3ef0, 'control')
    plan.retire(0x3b4320, 0x3b44a8)
    for pc, method in ((0x3b3970, 'close'), (0x3b39c8, 'seek'), (0x3b3a60, 'tell'),
                       (0x3b3c40, 'stop'), (0x3b3d28, 'status'), (0x3b3d68, 'completed_bytes')):
        before(pc, 'before_source', 'cpu', 'symbol:' + owner + 'SourceAction::' + method, result='return_true')
    for pc, method in ((0x3b3528, 'retire_source'), (0x3b3d00, 'retire_source'), (0x3b39a0, 'release_source')):
        before(pc, method, 'word:16')
    before(0x3b3a98, 'source_read', 'cpu', result='return_false')
    before(0x3b3550, 'service_source', 'cpu', result='return_false')
    plan.replace(0x3b3588, 0x3b358c, instruction(image, 0x3b3588), header, owner + 'read_source_slot',
                 'cpu', result='jump:003B358C', retired='remove', budget=1)
    plan.after(0x3b18c4, instruction(image, 0x3b18c4), header, owner + 'bind_source_request', 'cpu')
    before(0x35b9e0, 'select_source_request', 'cpu')


def fmv(plan, image):
    header, owner = 'at1_fmv_hooks.hpp', 'ps2::renderer::at1_fmv::'
    for first, end, budget in (
            (0x14cd64, 0x14cdd8, 0), (0x14cf7c, 0x14cfb4, 0),
            (0x14d458, 0x14d460, 2), (0x14d460, 0x14d480, 0),
            (0x14d4c4, 0x14d524, 0), (0x14d554, 0x14d55c, 2),
            (0x14d578, 0x14d598, 0), (0x14d598, 0x14d5a0, 0)):
        plan.skip(first, end, instruction(image, first), end, budget=budget)
    plan.retire(0x14d078, 0x14d230, retired='trap')
    plan.replace(0x14d480, 0x14d4b0, instruction(image, 0x14d480), header,
                 owner + 'initialize_native_descriptor', 'cpu', result='jump:0014D4B0')
    for pc, method in ((0x14d4b0, 'begin_native'), (0x14d548, 'bind_native_column')):
        plan.before(pc, instruction(image, pc), header, owner + method, 'cpu')
