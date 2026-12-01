"""Keep the game's frame cadence while deleting obsolete graphics SDK work."""
from hashlib import sha256
import re

from resource_profile import load_profile, validate_elf

SPANS = (
    (0x106a0c, 0x106b50, '5c8f6bb38073d2d7c821289973cd2246c89197197b5e39f61cbe36ff3374b43c'),
    (0x106b6c, 0x106c68, 'edf653a848604524f243f94e03ea5d2164326642f9acee95dce7af75d837aecb'),
)


def part(text, first, last):
    a, b = f'L_{first:08X}:\n', f'L_{last:08X}:\n'
    if text.count(a) != 1 or text.count(b) != 1 or text.index(a) >= text.index(b):
        raise ValueError('frame cadence source boundaries changed')
    return text[text.index(a):text.index(b)]


def instrument_unit(name, text, elf):
    if name != 'unit_0001.cpp':
        return text
    validate_elf(elf, load_profile())
    for first, last, pin in SPANS:
        old = part(text, first, last)
        if sha256(old.encode()).hexdigest() != pin:
            raise ValueError(f'frame cadence AOT changed: {first:#x}')
        # Only the actual EE frame and callee-saved registers precede the
        # obsolete DMA/SDK section. No source display cursor is consulted.
        prefix = old[:old.index('    c.r[15].sd[0] = static_cast<std::int32_t>(0x00AE0000u);')]
        if first == 0x106a0c:
            changed = prefix + '    c.budget -= 5;\n    goto L_00106A90;\n' + old[old.index('L_00106A90:\n'):]
            start = changed.index('    c.r[4].d[0] = 0ull + 0ull;', changed.index('L_00106B04:\n'))
            end = changed.index('L_00106B28:\n', start)
            # Six real counter instructions remain. The discarded SDK poll
            # and its arguments had no CPU result or native work to finish.
            changed = changed[:start] + '    c.budget -= 6;\n' + changed[end:]
            changed = changed.replace('L_00106B28:\n', '', 1)
        else:
            changed = (prefix + '    set32(c.r[15], ld32(c.r[16].w[0] + 36u));\n'
                       '    c.budget -= 6;\n' + old[old.index('L_00106BF4:\n'):])
            start = changed.index('L_00106C14:\n')
            end = changed.index('L_00106C20:\n', start)
            changed = changed[:start] + 'L_00106C14:\n' + changed[end:]
            changed = changed.replace('L_00106C20:\n', '', 1)
        # Every surviving callback continuation authenticates on first use
        # after a source write or checkpoint restore. Old transport resumes
        # have no execution path in version 25.
        changed = re.sub(r'^(L_[0-9A-F]{8}:\n)',
                         r'\1    ps2::frame_finish_source::authenticate();\n', changed, flags=re.M)
        retained = set(re.findall(r'^L_([0-9A-F]{8}):$', changed, re.M))
        retired = [pc for pc in re.findall(r'^L_([0-9A-F]{8}):$', old, re.M) if pc not in retained]
        changed += ''.join(f'L_{pc}:\n' for pc in retired)
        changed += '    ps2::frame_finish_source::retired();\n'
        text = text.replace(old, changed, 1)
    return '#include "at1_frame_finish_source.hpp"\n' + text
