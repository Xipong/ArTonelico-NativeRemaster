"""Bind intact authored TIM acquisition/teardown boundaries to native HSE assets."""
from hashlib import sha256
from struct import unpack_from

from resource_profile import load_profile, validate_elf

# Half-open original AOT bodies. Hash the owned slices, not unrelated functions
# in the same unit, so transforms on independent owners can compose.
SITES = {
    'unit_0002.cpp': (
        (0x10A3A8, 0x10A534, 'f3457df705a1523d485b845075840bdcbed36680d48805bd5b1c4e26b2d6446b', 'pre_tim(c)'),
    ),
    'unit_0003.cpp': (
        (0x10C5D8, 0x10C638, '545a9dc05ff8ae104d1734b69151db5069d1f7d09c84843cad3081402b0f66db', 'session().reset()'),
        (0x10D0B0, 0x10D148, '2230b100ca9045fc03b47b05bb7f93e74c41f8bcbee2a2b9c098120d44087252', 'retire(c)'),
        (0x10D520, 0x10D840, '91b359e28937ea53b6f57e9489a2a9c08674b5fbbeae75643321a0e78a6e4151', 'foreign_tim(c)'),
    ),
}
# The declarations at the seam bind its ABI only in the retail ELF. In
# particular, the named and pack loaders preserve source + descriptor and
# use their current caller SP as the output length address; 103aa4 writes it.
ELF_WORDS = {
    0x10A3A8: 0x27bdffa0, 0x10C5D8: 0x27bdfff0, 0x10D0B0: 0x27bdfff0,
    0x10D520: 0x27bdffb0, 0x103AA4: 0xae2f0000,
    0x10D7D0: 0x24020001, 0x10D7D4: 0xdfb00000,
    0x10CAC8: 0x0c0408a6, 0x10CAF4: 0x0c043548, 0x10CB08: 0x0c0428ea,
    0x19EDA4: 0x0c040e71, 0x19EDEC: 0x0c043548, 0x19EE00: 0x0c0428ea,
    0x10A62C: 0x260400d0, 0x10A630: 0x0c0cf8d0, 0x10A634: 0x8e050064,
    0x10A6F4: 0x26040070, 0x10A6F8: 0x0c0cf8d0, 0x10A6FC: 0x8e050060,
    0x10CD4C: 0x26040070, 0x10CD50: 0x0c0cf8d0, 0x10CD54: 0x8e050060,
    0x10CEF4: 0x260400d0, 0x10CEF8: 0x96050130, 0x10CF08: 0x8e0f0064,
    0x10CF0C: 0x0c0cf8d0, 0x10CF10: 0x00af2821,
    0x114898: 0x0c0432f5, 0x1148e0: 0x0c043360,
    0x115AE8: 0x0c0432f5, 0x115B30: 0x0c043360,
    0x40f458: 63, 0x40f45c: 0x636301, 0x40f460: 0x94bc60,
    0x49C370: 785, 0x49C374: 0x636301, 0x49C378: 0x951470,
}


def authenticate_elf(elf):
    image = validate_elf(elf, load_profile())
    for pc, expected in ELF_WORDS.items():
        if unpack_from('<I', image.read(pc, 4))[0] != expected:
            raise ValueError(f'effect asset ELF instruction drift: 0x{pc:x}')
    for address, name in ((0x94bc60, b'res/TIM/status/MOYOU.tim\0'),
                          (0x951470, b'res/TIM/battle/AT_BATTLE.tm2\0')):
        if image.read(address, len(name)) != name:
            raise ValueError(f'effect asset ELF registry path drift: {name!r}')
    return image


def body(text, lo, hi):
    first, last = f'\nL_{lo:08X}:\n', f'\nL_{hi:08X}:\n'
    if text.count(first) != 1 or text.count(last) != 1:
        raise ValueError(f'effect asset AOT label drift: 0x{lo:x}..0x{hi:x}')
    start = text.index(first)
    end = text.index(last)
    if end <= start:
        raise ValueError(f'effect asset AOT label order drift: 0x{lo:x}..0x{hi:x}')
    return text[start:end]


def instrument_tim2_sites(text, sites, source=''):
    # The original delay-slot source read precedes the scope. A call through
    # the AOT trampoline still follows the ordinary SDK route.
    for lo, hi, pin, palette in sites:
        old = body(text, lo, hi)
        if sha256(old.encode('ascii')).hexdigest() != pin:
            raise ValueError(f'TIM2 AOT submit drift: {lo:#x}')
        call = 'unit_008F(c, 158u, depth + 1u);'
        assert old.count(call) == 1
        scoped = '{ ps2::at1_tim2_transfer::Scope receipt(c, '+str(palette).lower()+source+'); '+call+' }'
        text = text.replace(old, old.replace(call, scoped), 1)
    return '#include "at1_tim2_transfer.hpp"\n'+text


def instrument_tim2_submit(text):
    return instrument_tim2_sites(text, (
        (0x10A62C,0x10A638,'1ffd4a39c756f901f7ae033898bc28dabdee35900792d4767b737a008051f02b',True),
        (0x10A6F4,0x10A700,'94e2ee7c9d29f2581f94937a413383d70eaa8403d8a82cedd8961a6401e32697',False),
    ))


def instrument_tim2_manager(text):
    return instrument_tim2_sites(text, (
        (0x10CD4C, 0x10CD58, '369e29c9ca5f4b77f7ae1b802725adf8cff894d77f723508d523afd1ad75f54b', False),
        (0x10CEF4, 0x10CF14, 'c460e0b3d74bdd163db2462342d5f597a6c5103324fd7522f4aaea1b68e7389f', True),
    ), ', ps2::at1_tim2_transfer::Source::texture_manager')


def instrument_unit(name, text):
    """Call only after authenticate_elf; text in/out for NATIVE_TRANSFORMS."""
    if name not in SITES:
        return text
    for lo, hi, pin, hook in SITES[name]:
        old = body(text, lo, hi)
        if sha256(old.encode('ascii')).hexdigest() != pin:
            raise ValueError(f'effect asset AOT body drift: {name}:0x{lo:x}')
        label = f'\nL_{lo:08X}:\n'
        text = text.replace(label, f'{label}    ps2::at1_native_effect_assets::{hook};\n', 1)
        if lo == 0x10D520:
            finish = '\nL_0010D7D4:\n'
            assert old.count(finish) == 1 # already covered by the authenticated body
            text = text.replace(finish, finish+'    ps2::at1_native_effect_assets::finish_tim2(c);\n', 1)
    if name=='unit_0002.cpp':
        text=instrument_tim2_submit(text)
    if name=='unit_0003.cpp':
        text=instrument_tim2_manager(text)
    return '#include "at1_native_effect_assets.hpp"\n' + text
