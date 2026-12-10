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
    plan.load(0x13ebcc, DIALOGUE_WORDS[0x13ebcc], header, session + 'pressed_read',
              'cpu', 'source_ram', 'loaded')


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


# Consumer identity is an instruction address. The admitted ELF supplies the
# decoded word; generated unit partitioning and C++ layout are not bindings.
def instruction(image, pc):
    return int.from_bytes(image[pc - 0xff000:pc - 0xff000 + 4], 'little')


POINTER_SITES = (0x18bdd0, 0x18c0a8, 0x2bee10, 0x195d74)
POINTER_MENU_SITES = (0x2bec78, 0x2bec40, 0x2bf4ec, 0x2bf064, 0x2bf544,
                      0x2bf5b0, 0x2bf5dc, 0x2bf6ac, 0x2bf6cc)
FIELD_SITES = (0x199758, 0x198fe0, 0x1c0eb4, 0x1c1548, 0x1c15a4)
DESKTOP_HEADER = 'input/desktop/coordinator.hpp'
DESKTOP_SESSION = 'ps2::at1_desktop_pointer::session().'


def pointer(plan, image, *, desktop_modal):
    for pc in POINTER_SITES + (POINTER_MENU_SITES if desktop_modal else ()):
        plan.before(pc, instruction(image, pc), DESKTOP_HEADER,
                    DESKTOP_SESSION + 'before_instruction', 'cpu', 'pc', 'source_ram',
                    first=pc in (0x18bdd0, 0x195d74))
    plan.load(0x11e870, instruction(image, 0x11e870), DESKTOP_HEADER,
              DESKTOP_SESSION + 'selector_pressed', 'cpu', 'writable_source_ram', 'loaded')
    if desktop_modal:
        for pc in FIELD_SITES:
            plan.before(pc, instruction(image, pc), DESKTOP_HEADER,
                        DESKTOP_SESSION + 'field_observe', 'cpu', 'pc')
        plan.replace(0x199650, 0x199754, instruction(image, 0x199650), 'at1_qmap_atlas.hpp',
                     'ps2::at1_qmap_atlas::prepare_field_world_camera', 'cpu', result='jump:00199754')


RECIPE_SITES = (
    (0x117e68, 'row_rendered'),
    (0x142338, 'list_begin'),
    (0x142704, 'list_rendered'),
    (0x312ec8, 'recipe_enter'),
    (0x3132e8, 'before_mapping'),
    (0x313558, 'recipe_return'),
    (0x317488, 'allocation_ready'),
    (0x317490, 'allocation_retire'),
)
RECIPE_DESKTOP_SITES = {
    'items': (0x2c54a4, 0x2c4ca8, 0x2c54bc, 0x2c44cc, 0x2c479c, 0x2c4ad0,),
    'shop': (0x2dc1f0, 0x2dcc9c,),
    'shop_quantity': (0x11f7e4, 0x11fa74, 0x30944c, 0x309578,),
    'items_target': (0x2c20cc, 0x2c22a4, 0x2c22d4, 0x2c1014, 0x3285d8, 0x328628, 0x11715c,),
}
QUANTITY_READS = (0x11f818, 0x11f860, 0x11f8ac, 0x11f8e4, 0x11f94c, 0x11f9bc)


def recipe(plan, image, *, desktop_modal):
    for pc, seam in RECIPE_SITES:
        plan.before(pc, instruction(image, pc), DESKTOP_HEADER, DESKTOP_SESSION + 'recipe_observe',
                    'cpu', 'symbol:ps2::at1_recipe_pointer::Seam::' + seam, 'source_ram')
    if desktop_modal:
        for method, pcs in RECIPE_DESKTOP_SITES.items():
            for pc in pcs:
                plan.before(pc, instruction(image, pc), DESKTOP_HEADER,
                            DESKTOP_SESSION + method + '_observe', 'cpu', 'pc', 'source_ram')
        plan.load(0x11e900, instruction(image, 0x11e900), DESKTOP_HEADER,
                  DESKTOP_SESSION + 'selector_pressed', 'cpu', 'writable_source_ram', 'loaded', 'constant:00000001')
        for pc in QUANTITY_READS:
            plan.load(pc, instruction(image, pc), DESKTOP_HEADER,
                      DESKTOP_SESSION + 'shop_quantity_pressed', 'cpu', 'source_ram', 'loaded')
    else:
        plan.load(0x11e870, instruction(image, 0x11e870), DESKTOP_HEADER,
                  DESKTOP_SESSION + 'selector_pressed', 'cpu', 'writable_source_ram', 'loaded')


BATTLE_SITES = (
    (0x1ced54, 'target_draw_begin'),
    (0x1cf648, 'target_draw_end'),
    (0x1d573c, 'body_enter'),
    (0x1d5104, 'actor_reset'),
    (0x1db800, 'body_renderer'),
    (0x1e2704, 'before_target_selector'),
    (0x1d04c8, 'command_enter'),
    (0x1d0698, 'command_ready'),
    (0x1d07f0, 'command_return'),
    (0x1d12e4, 'target_enter'),
    (0x1d15c8, 'target_return'),
    (0x1d149c, 'target_ready'),
    (0x2ba528, 'draw_begin'),
    (0x2ba8b8, 'draw_end'),
    (0x2ba288, 'icon_enter'),
    (0x2ba510, 'label_drawn'),
    (0x2b9df4, 'before_selector'),
    (0x2b9da8, 'before_ring_navigation'),
)


def battle(plan, image, *, desktop_modal):
    header, owner = 'at1_battle_pointer.hpp', 'ps2::at1_battle_pointer::'
    for pc, seam in BATTLE_SITES:
        plan.before(pc, instruction(image, pc), header, owner + 'notify',
                    'cpu', 'symbol:' + owner + 'Seam::' + seam)
    for pc in (0x1e2710,) + (() if desktop_modal else (0x11e870,)):
        plan.load(pc, instruction(image, pc), header, owner + 'scoped_read', 'cpu', 'loaded')
    plan.load(0x1e2730, instruction(image, 0x1e2730), header, owner + 'scoped_cancel_read', 'cpu', 'loaded')
    for pc, down in ((0x1e2754, 0), (0x1e27d4, 1)):
        plan.load(pc, instruction(image, pc), header, owner + 'scoped_navigation_read',
                  'cpu', 'loaded', f'constant:{down:08X}')
    for pc in (0x2b9dc0, 0x2b9ddc, 0x11edf4, 0x11ee34):
        plan.load(pc, instruction(image, pc), header, owner + 'scoped_ring_read', 'cpu', 'loaded', 'pc')
