"""Bind authored TIM acquisition, HSE playback and HiP attachments at EE instructions."""
from hashlib import sha256
from struct import unpack_from

from aot_stage import ELF_VMA_BIAS, retail_instruction as instruction
from resource_profile import load_profile, validate_elf

# The declarations at the seam bind its ABI only in the retail ELF. In
# particular, the named and pack loaders preserve source + descriptor and
# use their current caller SP as the output length address; 103aa4 writes it.
ELF_WORDS = {
    0x10A3A8: 0x27bdffa0, 0x10C5D8: 0x27bdfff0, 0x10D0B0: 0x27bdfff0,
    0x10D520: 0x27bdffb0, 0x103AA4: 0xae2f0000,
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
    # HiP attachment: prologue, Clip and Joint returns, then the original
    # LD s0..s5,ra / JR ra / ADDIU sp,sp,224 epilogue.
    0x1543a8: 0x27bdff20, 0x154468: 0x0040202d, 0x1546b4: 0x0040202d,
    0x1546cc: 0xdfb000a0, 0x1546d0: 0xdfb100a8, 0x1546d4: 0xdfb200b0,
    0x1546d8: 0xdfb300b8, 0x1546dc: 0xdfb400c0, 0x1546e0: 0xdfb500c8,
    0x1546e4: 0xdfbf00d0, 0x1546e8: 0x03e00008, 0x1546ec: 0x27bd00e0,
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


HSE_PLAYBACK = (
    (0x125e80, 0x12609c, 'tick'), (0x12609c, 0x1261d8, 'reverse_tick'),
    (0x1261d8, 0x126258, 'rewind'), (0x126258, 0x126278, 'select_animation'),
    (0x126278, 0x126328, 'select_cel'),
)


def hse_timeline(plan, image):
    header, owner = 'at1_hse_timeline.hpp', 'ps2::at1_hse_timeline::'
    for first, last, action in HSE_PLAYBACK:
        plan.replace(first, last, instruction(image, first), header, owner + 'run',
                     'cpu', 'symbol:' + owner + 'Action::' + action)
    for pc, method, register in ((0x12a508, 'retire', 4), (0x12a528, 'retire_table', 4),
                                  (0x12a9ac, 'publish', 16), (0x12ad30, 'publish', 23)):
        plan.before(pc, instruction(image, pc), header, owner + method, f'word:{register}')
    plan.after(0x12addc, 0xaeef0004, header, owner + 'publish', 'word:23')


def hip_attachment(plan):
    header, owner = 'at1_hip_game_pose.hpp', 'ps2::hip_pose::'
    plan.before(0x1543a8, ELF_WORDS[0x1543a8], header, owner + 'query_attachment', 'cpu', result='return_true')
    # Keep both guest lookups and their resumable return PCs. Save the Clip
    # link at SP until the Joint result is available, then rejoin at LD s0.
    plan.replace(0x154468, 0x154648, ELF_WORDS[0x154468], 'ps2/memory.hpp', 'ps2::st32',
                 'word:29', 'word:2', result='jump:00154648')
    plan.replace(0x1546b4, 0x1546cc, ELF_WORDS[0x1546b4], header, owner + 'bind_attachment',
                 'cpu', result='jump:001546CC')
    plan.before(0x1546e8, ELF_WORDS[0x1546e8], header, owner + 'charge_attachment_export', 'cpu')


def effect_assets(plan, image, *, stages):
    hse_timeline(plan, image)
    hip_attachment(plan)
    header, owner = 'at1_native_effect_assets.hpp', 'ps2::at1_native_effect_assets::'
    for pc, method in ((0x10a3a8, 'pre_tim'), (0x10d0b0, 'retire'),
                       (0x10d520, 'foreign_tim')):
        plan.before(pc, ELF_WORDS[pc], header, owner + method, 'cpu')
    plan.before(0x10c5d8, ELF_WORDS[0x10c5d8], header, owner + 'reset')
    header, owner = 'at1_texture_manager.hpp', 'ps2::at1_texture_manager::'
    plan.before(0x10c5d8, ELF_WORDS[0x10c5d8], header, owner + 'retire', 'cpu', 'constant:0')
    plan.before(0x10a7e0, instruction(image, 0x10a7e0), header, owner + 'retire', 'cpu', 'word:16')
    if 'screen' not in stages:
        # In the final player 10C8D4 already retires the descriptor before RAM is freed.
        plan.before(0x10d12c, instruction(image, 0x10d12c), header, owner + 'retire', 'cpu', 'word:16')
    for pc in (0x10cbd4, 0x10cd80):
        plan.before(pc, instruction(image, pc), header, owner + 'require_manager_source')
    for first, last, palette in ((0x10cc28, 0x10cd64, 0), (0x10cdc0, 0x10cf28, 1)):
        plan.replace(first, last, instruction(image, first), header, owner + 'upload',
                     'cpu', f'constant:{palette}', result=f'jump:{last:08X}')

    header = 'at1_texture_upload_binding.hpp'
    code = image[0x10a534 - ELF_VMA_BIAS:0x10a7c8 - ELF_VMA_BIAS]
    plan.assets[header] = ('#pragma once\n#include "at1_texture_manager.hpp"\n'
        'namespace ps2::at1_texture_manager {\n'
        'inline constexpr std::uint8_t upload_code[]={' + ','.join(map(str, code)) + '};\n'
        'inline constexpr UploadBinding upload_binding{0x10a534u,upload_code};\n}\n').encode()
    binding = 'symbol:' + owner + 'upload_binding'
    plan.replace(0x10a534, 0x10a720, instruction(image, 0x10a534), header, owner + 'preload',
                 'cpu', binding, result='guest_return')
    # Leave the first five source prologue instructions intact.
    plan.replace(0x10a734, 0x10a7a4, instruction(image, 0x10a734), header, owner + 'normalize_palette',
                 'cpu', binding, result='jump:0010A7A4')
