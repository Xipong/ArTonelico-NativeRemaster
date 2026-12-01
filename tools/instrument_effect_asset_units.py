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

# The source publisher owns these complete upload tails. Their original
# loader and lifetime bodies establish descriptor dimensions and reuse.
SOURCE_IMAGE_BODIES = (
    (0x10A534,0x10A720,'cff4d8641460c115604af77fae68f9406618fe965a2fe7bdf29b3366ffe04350'),
    (0x10CBD4,0x10CF40,'e0956f9b538cd0787ccacc03349c0e08b0cf0a3af8360e43558c663e93558ca3'),
    (0x10A7C8,0x10A804,'864b42c42d9aead286e93c78ef90f26cb9a7b3bd24112e912239f2ab83571021'),
    (0x10C5D8,0x10C638,'8ccc07c612558a79e42d8499289860fa20aaaef6ae73434f25ea211eb4321b61'),
    (0x10D0B0,0x10D148,'5c4e299c5505ec7317fd35ab43526d53083d1a9223cfa8993882b565472377c0'),
    (0x109C24,0x109D88,'3810d1556f1e0633b4537366885396338a709a46dae372e9584dc3a6f2d99c92'),
    (0x109E94,0x109F70,'84756a7bf4524ea0cf64153c50a0c9cd5cd46028d6bebfccf395d8ca24b95d20'),
    (0x10A720,0x10A7C8,'764ce5b6ee59c2dc18ce59721489f62d8bc9fa0fb9e0783ca6f367e3e159238d'),
    (0x10CAA8,0x10CB58,'14739449cd856190739e2bbf5705917e24ceb5d616be36dc6ff8194701d841b5'),
    (0x10E194,0x10E264,'fec6d428d979815abf71d173d772dfd02f76bb7af6cfbe3e002d0de2d969862a'),
)
SOURCE_LIFETIMES = {
    'unit_0002.cpp': ((0x10A7C8,0x10A804,
        '30b043dbfd2f5f2ac381b17b369bfcd3ebc7f193840e348cea72a9b34517afc0',0x10A7E0,'c.r[16].w[0]'),),
    'unit_0003.cpp': (
        (0x10C5D8,0x10C638,'545a9dc05ff8ae104d1734b69151db5069d1f7d09c84843cad3081402b0f66db',0x10C5D8,'0'),
        (0x10D0B0,0x10D148,'2230b100ca9045fc03b47b05bb7f93e74c41f8bcbee2a2b9c098120d44087252',0x10D12C,'c.r[16].w[0]'),
    ),
}


def authenticate_elf(elf):
    image = validate_elf(elf, load_profile())
    for lo,hi,pin in SOURCE_IMAGE_BODIES:
        if sha256(image.read(lo,hi-lo)).hexdigest()!=pin:
            raise ValueError(f'native texture source ELF drift: {lo:#x}')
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


def upload_prefix(elf):
    image=authenticate_elf(elf)
    code=image.read(0x10A534,0x10A7C8-0x10A534)
    return ('#include "at1_texture_manager.hpp"\nnamespace {\n'
            'constexpr std::uint8_t at1_texture_upload_code[]={'+','.join(map(str,code))+'};\n'
            'constexpr ps2::at1_texture_manager::UploadBinding at1_texture_upload_binding'
            '{0x10a534u,at1_texture_upload_code};\n}\n')


def instrument_tim2_submit(text,elf):
    import re
    original=body(text,0x10A534,0x10A720)
    if sha256(original.encode('ascii')).hexdigest()!='ad500d74d3457d91f9e0170e75ec785b0524b856fb200505f4f55036504ddbbf':
        raise ValueError('native texture-preload complete body drift')
    labels=re.findall(r'^L_([0-9A-F]{8}):$',original,re.M)
    replacement=('\nL_0010A534:\n'
        '    ps2::at1_texture_manager::preload(c, at1_texture_upload_binding);\n'
        '    c.pc=c.r[31].w[0];return;\n')
    replacement+=''.join(f'\nL_{label}:\n' for label in labels[1:])
    replacement+='    throw std::runtime_error("Retired texture-preload placement continuation");\n'
    text=text.replace(original,replacement,1)
    return upload_prefix(elf)+text


def instrument_tim2_normalize(text):
    import re
    original=body(text,0x10A720,0x10A7C8)
    if sha256(original.encode('ascii')).hexdigest()!='78aa2f53c3a8b5ddfef740fd0a85a665145520adbb9cea75341545c5cb78c0da':
        raise ValueError('native palette-normalization complete body drift')
    old=body(text,0x10A720,0x10A7A4)
    labels=re.findall(r'^L_([0-9A-F]{8}):$',old,re.M)
    replacement=('\nL_0010A720:\n'
        '    set32(c.r[29], c.r[29].w[0] - 32u);\n'
        '    st64(c.r[29].w[0], c.r[16].d[0]);\n'
        '    st64(c.r[29].w[0] + 8u, c.r[17].d[0]);\n'
        '    st64(c.r[29].w[0] + 16u, c.r[31].d[0]);\n'
        '    c.r[16].d[0] = c.r[4].d[0]; c.budget -= 5;\n'
        '    ps2::at1_texture_manager::normalize_palette(c, at1_texture_upload_binding);\n'
        '    c.r[15].d[0] = ld64(c.r[16].w[0] + 32u);\n'
        '    goto L_0010A7A4;\n')
    replacement+=''.join(f'\nL_{label}:\n' for label in labels[1:])
    replacement+='    throw std::runtime_error("Retired palette-normalization graphics continuation");\n'
    return text.replace(old,replacement,1)


def instrument_tim2_manager(text):
    import re
    original=body(text,0x10CBD4,0x10CF40)
    if sha256(original.encode('ascii')).hexdigest()!='90b48e027d51a94335461b7d298fc5f07a937e01e86d1837fef3b4869357eb36':
        raise ValueError('native texture-manager complete body drift')
    for lo,hi,palette in ((0x10CC28,0x10CD64,False),(0x10CDC0,0x10CF28,True)):
        old=body(text,lo,hi)
        labels=re.findall(r'^L_([0-9A-F]{8}):$',old,re.M)
        replacement=(f'\nL_{lo:08X}:\n'
            f'    ps2::at1_texture_manager::upload(c, {str(palette).lower()});\n'
            f'    goto L_{hi:08X};\n')
        replacement+=''.join(f'\nL_{label}:\n' for label in labels[1:])
        replacement+='    throw std::runtime_error("Retired texture-manager placement continuation");\n'
        text=text.replace(old,replacement,1)
    for first in (0x10CBD4,0x10CD80):
        label=f'\nL_{first:08X}:\n'
        text=text.replace(label,label+'    ps2::at1_texture_manager::require_manager_source();\n',1)
    return '#include "at1_texture_manager.hpp"\n'+text


def instrument_tim2_lifetimes(text,name):
    for lo,hi,pin,pc,address in SOURCE_LIFETIMES.get(name,()):
        old=body(text,lo,hi)
        if sha256(old.encode('ascii')).hexdigest()!=pin:
            raise ValueError(f'native texture lifetime AOT drift: {lo:#x}')
        label=f'\nL_{pc:08X}:\n'
        if old.count(label)!=1:
            raise ValueError(f'native texture lifetime label drift: {pc:#x}')
        text=text.replace(label,label+f'    ps2::at1_texture_manager::retire(c, {address});\n',1)
    return '#include "at1_texture_manager.hpp"\n'+text


def instrument_unit(name, text, elf):
    """Call only after authenticate_elf; text in/out for NATIVE_TRANSFORMS."""
    if name not in SITES:
        return text
    original=text
    text=instrument_tim2_lifetimes(text,name)
    for lo, hi, pin, hook in SITES[name]:
        old = body(original, lo, hi)
        if sha256(old.encode('ascii')).hexdigest() != pin:
            raise ValueError(f'effect asset AOT body drift: {name}:0x{lo:x}')
        label = f'\nL_{lo:08X}:\n'
        text = text.replace(label, f'{label}    ps2::at1_native_effect_assets::{hook};\n', 1)
        if lo == 0x10D520:
            finish = '\nL_0010D7D4:\n'
            assert old.count(finish) == 1 # already covered by the authenticated body
            text = text.replace(finish, finish+'    ps2::at1_native_effect_assets::finish_tim2(c);\n', 1)
    if name=='unit_0002.cpp':
        text=instrument_tim2_submit(text,elf)
        text=instrument_tim2_normalize(text)
    if name=='unit_0003.cpp':
        text=instrument_tim2_manager(text)
    return '#include "at1_native_effect_assets.hpp"\n' + text
