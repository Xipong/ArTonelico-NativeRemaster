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
