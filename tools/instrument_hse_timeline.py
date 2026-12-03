"""Replace the authored HSE playback entries after the effect graph bindings."""

from hashlib import sha256

from instrument_screen_font_units import retired


PLAYBACK = (
    (0x125e80, 0x12609c, 'tick', '2245537816c18e63088e77728f7cfcbba125c20fb5915d926d6d1ef8d0ee88b8'),
    (0x12609c, 0x1261d8, 'reverse_tick', 'c50dc3de35adb78bf46fac49f59a6f3a354ff6eca081a82341cd8b108bb256f4'),
    (0x1261d8, 0x126258, 'rewind', '48314f6889030f0e3b2dc2d037caa4299c231b4fe4ddc6a86a047432bb2f2ae5'),
    (0x126258, 0x126278, 'select_animation', '4aa930c4017334beb51a27afa14409b6893c809c2ff3a983c1d7054bd4f03f17'),
    (0x126278, 0x126328, 'select_cel', '9bd4fe88225d978865423db67904717036310564c57d28f009cf00a515b909ee'),
)


def block(text, start, end, expected):
    a, b = (f'\nL_{pc:08X}:\n' for pc in (start, end))
    if text.count(a) != 1 or text.count(b) != 1:
        raise ValueError(f'HSE timeline label drift at {start:#x}')
    section = text[text.index(a):text.index(b)]
    if sha256(section.encode('ascii')).hexdigest() != expected:
        raise ValueError(f'HSE timeline source drift at {start:#x}')
    return section


def transform(name, text):
    header = '#include "at1_hse_timeline.hpp"\n'
    if name == 'unit_0009.cpp':
        for start, end, action, pin in PLAYBACK:
            authored = block(text, start, end, pin)
            operation = (f'\nL_{start:08X}:\n'
                         f'    ps2::at1_hse_timeline::run<ps2::at1_hse_timeline::Action::{action}>(c);\n'
                         '    return;\n')
            obsolete = retired(authored, {start}).replace(
                'Retired font graphics continuation', 'Retired HSE animation continuation')
            text = text.replace(authored, operation + obsolete, 1)
        return header + text
    if name != 'unit_000A.cpp':
        return text

    resets = (
        (0x12a508, 0x12a528, 'retire', '1c8209e62fc43464f6c442ced399eedbd09f40efef507e3b87201b4de947d6aa'),
        (0x12a528, 0x12a5d8, 'retire_table', '0ccaf137e97ec2bebbe690ce923fa2d6686cda21a3ab6f1f5bc0e7bf21a08ac2'),
    )
    for start, end, action, pin in resets:
        authored = block(text, start, end, pin)
        label = f'\nL_{start:08X}:\n'
        text = text.replace(authored, authored.replace(
            label, label + f'    ps2::at1_hse_timeline::{action}(c.r[4].w[0]);\n', 1), 1)
    loads = (
        (0x12a9ac, 0x12a9c0, '\nL_0012A9AC:\n', 'c.r[16].w[0]',
         '75fa1d459c697d574ad0b7f018e915d086529fe7cd1d8f73371eb89540e286f0'),
        (0x12ad30, 0x12ad54, '\nL_0012AD30:\n', 'c.r[23].w[0]',
         '8de64f52aa41ef090f0fd3fbe467df0db2ec6a9fee2c05576e1bde49c2961514'),
        (0x12add0, 0x12adf4, '    st32((c.r[23].w[0] + 4u), c.r[15].w[0]);\n', 'c.r[23].w[0]',
         '58b6cc4b39395a70e3c8cd0e5e1432e96740a76e9f5a4d5970208a2a300a395d'),
    )
    for start, end, anchor, address, pin in loads:
        authored = block(text, start, end, pin)
        if authored.count(anchor) != 1:
            raise ValueError(f'HSE timeline publication drift at {start:#x}')
        text = text.replace(authored, authored.replace(
            anchor, anchor + f'    ps2::at1_hse_timeline::publish({address});\n', 1), 1)
    return header + text
