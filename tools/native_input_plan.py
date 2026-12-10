"""Input observations at decoded EE instructions, independent of C++ layout."""
from pathlib import Path
import re


DIALOGUE_UNITS = ('unit_000F.cpp', 'unit_0010.cpp')
DIALOGUE_WORDS = {
    0x140188: 0x822f0002, 0x1401e0: 0x02c0202d, 0x1401ec: 0x0c044e2d,
    0x13ebbc: 0x81cf096a, 0x13ebcc: 0x8defea30, 0x13ebd0: 0x31ef6000,
    0x132510: 0x27bdfff0, 0x11700c: 0xc6a00010, 0x117154: 0x0c047f74,
    0x120e4c: 0x8d720004, 0x120ed4: 0x8fae0024,
    0x13e8c0: 0x0c044e2d, 0x13e90c: 0xdfbf0040,
    0x13e4c0: 0x27bdffc0, 0x13eff8: 0xa6300000,
    0x13eb64: 0xa5fe0000, 0x13ec2c: 0xa6340000, 0x13ee40: 0xa5ee0000,
    0x13f560: 0xa1cf0013, 0x13f5b8: 0xa1cf0013,
    0x13f620: 0xa1cf0013, 0x13f668: 0xa1ca0013,
}
# The slot is the store's base register, before the original store, including
# when the instruction belongs to a taken or untaken branch's delay slot.
DIALOGUE_LIFETIMES = (
    (0x13e4c0, 'constant:00000000'), (0x13eff8, 'word:17'),
    (0x13eb64, 'word:15'), (0x13ec2c, 'word:17'), (0x13ee40, 'word:15'),
    (0x13f560, 'word:14'), (0x13f5b8, 'word:14'),
    (0x13f620, 'word:14'), (0x13f668, 'word:14'),
)


def dialogue(plan, *, desktop_modal):
    header = 'input/desktop/coordinator.hpp' if desktop_modal else 'at1_dialogue_pointer.hpp'
    owner = 'ps2::at1_desktop_pointer' if desktop_modal else 'ps2::at1_dialogue_pointer'
    session = owner + '::session().'
    for pc, method in ((0x1401e0, 'before_draw'), (0x1401ec, 'after_draw')):
        plan.before(pc, DIALOGUE_WORDS[pc], header, session + method, 'cpu', 'source_ram')
    for pc in (0x13e8c0, 0x13e90c):
        plan.before(pc, DIALOGUE_WORDS[pc], header, session + 'finish_balloon', 'cpu', 'pc')
    for pc, slot in DIALOGUE_LIFETIMES:
        plan.before(pc, DIALOGUE_WORDS[pc], header, session + 'native_lifetime',
                    'source_ram', 'pc', slot)
    # Keep the original load and its following mask/branch. The native owner
    # filters exactly its loaded value; it never replaces the global pad word.
    plan.after(0x13ebcc, DIALOGUE_WORDS[0x13ebcc], header, session + 'pressed_read',
               'cpu', 'source_ram', 'word:15', result='word:15')


def keyboard_sites():
    manifest = Path(__file__).resolve().parents[1] / 'native/at1_menu_keyboard_sites.inc'
    sites, words = {}, {
        0x2d3884: 0x31ef2008, 0x2d389c: 0xa60f0000,
        0x2d3908: 0x29ef0708, 0x2d390c: 0x15e00008,
        0x2d3910: 0x2402ffff, 0x2d391c: 0xa6000000,
        0x2e4bd4: 0x27bdfff0, 0x2e4bf4: 0x0c0b7522,
    }
    entry = re.compile(r'AT1_MENU_SITE\(0x([0-9A-F]{4}), (0x[0-9a-f]+), (0x[0-9a-f]+), \w+\)')
    for row in manifest.read_text(encoding='ascii').splitlines():
        if not row or row.startswith('//'):
            continue
        match = entry.fullmatch(row)
        if not match:
            raise ValueError(f'invalid keyboard hook row: {row}')
        unit, pc, word = match.groups()
        address = int(pc, 16)
        if address in words:
            raise ValueError(f'duplicate keyboard hook PC: {pc}')
        sites.setdefault(f'unit_{unit}.cpp', []).append(address)
        words[address] = int(word, 16)
    return {name: tuple(pcs) for name, pcs in sites.items()}, words


KEYBOARD_SITES, KEYBOARD_WORDS = keyboard_sites()


def keyboard(plan):
    for pcs in KEYBOARD_SITES.values():
        for pc in pcs:
            plan.before(pc, KEYBOARD_WORDS[pc], 'input/desktop/coordinator.hpp',
                        'ps2::at1_desktop_pointer::session().menu_keyboard_observe', 'cpu', 'pc')
