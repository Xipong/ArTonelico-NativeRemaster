"""Transfer EVD wait storage and its authored overlay and mode transitions."""

import re
import struct

from instrument_scene_units import block, sha


API = 'ps2::at1_event_vm::'
SPANS = {
    'unit_002D.cpp': (
        (0x1b447c, 0x1b44d8,
         '2f7ab30b786970df11ee0945d14ae14525028a02947801a4335d129666888aeb',
         '4eb7c496eb7fed2f069f4d5f1ed425fa20cc806734c73a2ac3ffad8a9afd9bb6'),
    ),
    'unit_0022.cpp': (
        (0x18B828, 0x18BDD0,
         '24e63bb2825228b10e41812e8cdd58cc099a95aa0727b103e81a1ecaa15c61f6',
         '0bfde927e58c44c46793bcc33ec255a512f725fa57121ecaff4ce60ee5653643'),
    ),
    'unit_0023.cpp': (
        (0x18C110, 0x18C428,
         '8053aec5d1e6be7cb9beb998b39ce4fd2b6206062173938f1eebec0761bc984f',
         'cb130194ef4ba5cff11e6ed091d7f37f2566db31cc76391bb487194afe6df5b9'),
    ),
    'unit_0024.cpp': (
        (0x190434, 0x19043C,
         'b2207cf5d58dbe53a1e5a319d1c97ef787e239e0674055cab8c544340312928e',
         'b90f039857ed8d794b9134b866c788ab6f53873edd19a3d6abd1a65d20de6871'),
        (0x191FA0, 0x1920A0,
         'f3dfd3368f85297ab34869ae9bee28d37905500f87596b6e57c3fea1e0844a6a',
         '77c59660a414074336a761c4b445122a050ffc374e66ea298ec69f56fb5e0e72'),
        (0x192488, 0x192490,
         '71aad05300410b2edce52197ddabdce2e7236b99742945f35192748367a6195c',
         '73cf6d1159ac8864cc8eb885d6d54e8654a8c8bcb14b5137407d1ad21841cb87'),
        (0x1925EC, 0x19260C,
         '99953aa1e21377940ab33c91ac41031dcd796976321ee81284cc2e57a2acd4a1',
         'abe2f53e738501d9527eb8f5ac3ce9d6dc4154b689ba0400fcfbfc34dab76f98'),
    ),
    'unit_0025.cpp': (
        (0x194650, 0x19467C,
         '209dbe680ec3619b9c746f876d8a77cb67230e1757e6db7727a5fa3aa5fb837a',
         '0230b0051400f7ad7e82c4ea1e9682f36f89bc9e49221dddb338735abb2d9d48'),
        (0x1946A4, 0x1946D8,
         'f376ce161107c1c4ee5f2b95e3dc4d5e99db2ffb23da56b08684847e81160fca',
         'cc20ee4fff81498e992d3c02ba13814b00210ea1ddcb4775b9ea93945a10342c'),
        (0x19475C, 0x194764,
         'fe57ce4d86997d18ce0d17d6e9f2688b5ccacd495b76258cdb0bf5db918de98d',
         '9fc35fed6c5249765137d8416c4bd875a786c1df2c37cd6d975652d5a1927281'),
        (0x194B94, 0x194BB8,
         '2623480ed2c0749552610efb7a8b21cfeaf9f65fea3b8503c094c329ec432e9a',
         'b745961077d1ee328b20ab68cfb414549717521f6daad644fa404116c4a7e1cd'),
        (0x194D44, 0x194D50,
         '8cf481a836cb80c1db4bbaf847ec982b9825b151f3b26bbb4f6d8a4d43268ac8',
         '0d10ad413581f77c06fe244969e92e6af76615588525adf88ad990cacca2829b'),
        (0x1954A4, 0x195738,
         '81a8705075b49856f80e7a8fae08600e309386d4e71983013e7153721658ece0',
         'fd2607960b1ffcc8ee71f49c72eb136473d372916a1bcd318297dd84c724a588'),
        (0x1959DC, 0x195A64,
         'd12a967180da0af8ec73138ba845bb7f649ef2ccab6a6c957d2d04333145bcd3',
         '5ff6eab67e88e266e2d46198df1344a0e92d9c8a513f6685a14d80824c9dc8d6'),
        (0x195B10, 0x195B28,
         '78e0c107889e6912b3db8d245e035dc16a39b2674624fac4a5b75692c5211d6c',
         '91f54823ec54944d1828bce82b2aa6a6d06dfb1a2274a79b5d93178ffdc9d2d6'),
        (0x195BB8, 0x195BCC,
         '305803c46bba81516f12632168c63649f3380f4b61d1c0af878b1ea80e719f7c',
         '4f5a8294764156d1b1a5baf63a6b531535d6d944620b3be76f79ac2b46cd0129'),
        (0x196150, 0x19615C,
         '07c9f8ee4e7ee1ecabc68974400810a3d4c3bd9718779e6a25e0202996af852b',
         '40d8f53cdbff503792e236437d8805ae7ef1186fae9767086ef6ad2a086a625d'),
    ),
    'unit_0026.cpp': (
        (0x1986F8, 0x1988CC,
         'a6775bc109c6ed515c79849c7a9bf9cf538f313a9c604d5b686ac3f087f736dd',
         'b847cd3c640d7babba2642d19ecb2705563ed2091593b7b80906aba9729fcfa0'),
    ),
}
DEAD_LOADER = (0x195BF8, 0x195CE8)


def substitute(source, before, after):
    if source.count(before) != 1:
        raise ValueError(f'event wait source mismatch for {before!r}')
    return source.replace(before, after)


def retire(source, lo, hi, replacement):
    old = block(source, lo, hi)
    remainder = source.replace(old, '')
    for label in re.findall(r'^L_[0-9A-F]{8}:', old, re.M):
        if f'goto {label[:-1]};' in remainder and label not in replacement:
            replacement += label + '\n'
    replacement += '    throw std::runtime_error("retired original EVD continuation");\n'
    return substitute(source, old, replacement)


def validate(files, image):
    for unit, spans in SPANS.items():
        source = files[unit].decode()
        for lo, hi, aot, elf in spans:
            if sha(block(source, lo, hi).encode()) != aot or sha(image.read(lo, hi-lo)) != elf:
                raise ValueError(f'event wait source drift at {lo:08X}')

    source = files['unit_0025.cpp'].decode()
    if f'L_{DEAD_LOADER[0]:08X}' in source:
        raise ValueError('unused alternate EVD loader acquired a generated entry')
    low, high = DEAD_LOADER
    if sha(image.read(low, high-low)) != '084041531620806fe7cbf194f13c05d758c59a77143f81243ec20c465498b088':
        raise ValueError('unused alternate EVD loader changed')
    for offset, base, size in image.segments:
        words = struct.iter_unpack('<I', image.data[offset:offset + (size & ~3)])
        for i, (word,) in enumerate(words):
            pc = base + 4 * i
            if low <= pc < high:
                continue
            opcode = word >> 26
            if low <= word < high and word % 4 == 0:
                raise ValueError('reference to unused alternate EVD loader')
            if opcode in (2, 3) and low <= (word & 0x3FFFFFF) * 4 < high:
                raise ValueError('jump to unused alternate EVD loader')
            branch = opcode in (1, 4, 5, 6, 7, 0x14, 0x15, 0x16, 0x17)
            cop_branch = opcode in (0x10, 0x11, 0x12) and (word >> 21) & 31 == 8
            if pc < 0x3F0000 and (branch or cop_branch):
                delta = (word & 0xFFFF) - (0x10000 if word & 0x8000 else 0)
                if low <= pc + 4 + 4 * delta < high:
                    raise ValueError('branch to unused alternate EVD loader')
    expected = (0x18C15C, 0x18C180, 0x18C218, 0x18C254, 0x18C260, 0x18C2B8,
                0x18C2F0, 0x18C31C, 0x18C34C, 0x18C408, 0x18C408, 0x18C35C,
                0x18C380, 0x18C408, 0x18C408, 0x18C3B4, 0x18C3C8, 0x18C3EC)
    if tuple(image.u32(0xA09CAC + i * 4) for i in range(len(expected))) != expected:
        raise ValueError('EVD wait dispatch table drift')
    if struct.unpack('<6I', image.read(0xA76F98, 24)) != (
            0x46D80000, 0x46E40000, 0x47140000, 0x470E0000, 0x3F800000, 0xBF800000):
        raise ValueError('EVD overlay default bounds or minimum pace changed')
    for pc, target in ((0x194BA4, 0x18C110), (0x18C3EC, 0x1988BC),
                       (0x1952AC, 0x18B828), (0x18BD98, 0x106B50),
                       (0x195AF4, 0x1954A4), (0x195B8C, 0x1954A4),
                       (0x195C80, 0x1954A4), (0x1960E4, 0x1954A4)):
        if image.u32(pc) != (0x0C000000 | target >> 2):
            raise ValueError(f'EVD wait caller drift at {pc:08X}')


def advance_overlays(source):
    for lo, hi, layer in ((0x18B970, 0x18B97C, 'background'),
                          (0x18BB1C, 0x18BB24, 'world'), (0x18BD00, 0x18BD0C, 'foreground')):
        span = block(source, lo, hi)
        replacement = (f'L_{lo:08X}:\n'
                       f'    {API}apply_overlay(c, c.r[18].w[0], {API}OverlayLayer::{layer});\n')
        source = substitute(source, span, replacement)
    return source


def start_overlays(source):
    # These are the six script dispatch entries. Solid and colored forms have
    # different argument widths but publish through the same context owner.
    replacement = ''
    for pc, layer, colored in ((0x191FA0, 'world', False), (0x191FD8, 'foreground', False),
                               (0x192010, 'foreground', True), (0x192018, 'background', False),
                               (0x19206C, 'background', True), (0x192074, 'world', True)):
        enum = API + f'OverlayLayer::{layer}'
        replacement += (f'L_{pc:08X}:\n'
                        '    {\n'
                        '        const auto args = c.r[19].w[0] + 4u * c.r[20].w[0];\n')
        if colored:
            replacement += ('        for (unsigned i = 0; i < 5; ++i) set32(c.r[5 + i], ld32(args + 4 + 4 * i));\n'
                            f'        {API}start_overlay(c, c.r[18].w[0], {enum}, true);\n'
                            '        set32(c.r[14], ld32(args));\n'
                            '        c.budget -= 12;\n'
                            '        [[clang::musttail]] return unit_0025(c, 162u, depth);\n')
        else:
            replacement += ('        const auto value = ld32(args + 4);\n'
                            '        const auto duration = ld32(args + 8);\n'
                            '        if (static_cast<std::int32_t>(duration) > 0) {\n'
                            '            set32(c.r[5], value);\n'
                            '            set32(c.r[6], duration);\n'
                            f'            {API}start_overlay(c, c.r[18].w[0], {enum}, false);\n'
                            '            c.budget -= 13;\n'
                            '            [[clang::musttail]] return unit_0025(c, 152u, depth);\n'
                            '        }\n'
                            f'        {API}snap_overlay(c.r[18].w[0], {enum}, value);\n'
                            '        c.budget -= 14;\n'
                            '        [[clang::musttail]] return unit_0025(c, 152u, depth);\n')
        replacement += '    }\n'
    return retire(source, 0x191FA0, 0x1920A0, replacement)


def context_lifetime(source):
    old = block(source, 0x1954A4, 0x19550C)
    before_first_fade = old.index('    { c.r[31].sd[0] = static_cast<std::int32_t>(0x001954E0u);')
    after_last_fade = old.index('    st8((c.r[17].w[0] + 148u),')
    source = substitute(source, old, old[:before_first_fade] +
                        '    c.budget -= 70;\n'
                        '    goto L_001954F0;\n'
                        'L_001954E0:\nL_001954E8:\n'
                        '    throw std::runtime_error("retired original EVD overlay initialization");\n'
                        'L_001954F0:\n' + old[after_last_fade:])
    source = substitute(source, ('    st8((c.r[17].w[0] + 279u), static_cast<std::uint8_t>(0u));\n'
                                 '    st16((c.r[17].w[0] + 280u), static_cast<std::uint16_t>(0u));\n'),
                        f'    {API}begin_context(c.r[17].w[0] - 832u);\n')
    return substitute(source, 'L_001959DC:\n',
                      f'L_001959DC:\n    {API}end_context(c.r[4].w[0]);\n')


def field_mode(source):
    old = block(source, 0x1986F8, 0x1988BC)
    native, count = re.subn(r'st8\(\(c\.r\[\d+\]\.w\[0\] - 31016u\), static_cast<std::uint8_t>\((0u|c\.r\[15\]\.w\[0\])\)\);',
                            lambda match: API + 'set_field_mode(' + ('false' if match[1] == '0u' else 'true') + ');', old)
    if count != 4:
        raise ValueError('event mode publication inventory changed')
    source = substitute(source, old, native)
    return retire(source, 0x1988BC, 0x1988CC, '')


def branch_selectors(source, writers):
    for lo, hi, context, value in writers:
        old = block(source, lo, hi)
        selector = f'c.r[{context}].w[0]'
        call = f'{API}set_branch_selector({selector}, {value});'
        source = substitute(source, old, substitute(old, f'st32(({selector} + 23272u), {value});', call))
    return source


def label_consumer(source, lo, hi, calculation, destination, label):
    old = block(source, lo, hi)
    tail = ('    set32(c.r[15], c.r[15].w[0] << 2);\n'
            '    set32(c.r[15], c.r[15].w[0] + c.r[18].w[0]);\n'
            f'    set32(c.r[{destination}], ld32((c.r[15].w[0] + 1184u)));\n')
    resolve = f'    set32(c.r[{destination}], {API}label_target(c.r[18].w[0], {label}));\n'
    return substitute(source, old, substitute(old, calculation + tail, resolve))


def event_flow(source, unit):
    if unit == 'unit_0024.cpp':
        source = branch_selectors(source, ((0x190434, 0x19043C, 17, 'c.r[2].w[0]'),
                                          (0x192488, 0x192490, 18, 'c.r[15].w[0]')))
        return label_consumer(source, 0x1925EC, 0x19260C, '', 4, 'c.r[15].w[0]')
    source = branch_selectors(source, ((0x19475C, 0x194764, 18, 'c.r[2].w[0]'),
                                      (0x194D44, 0x194D50, 18, 'c.r[15].w[0]'),
                                      (0x195B10, 0x195B28, 16, 'c.r[18].w[0]'),
                                      (0x195BB8, 0x195BCC, 16, 'c.r[18].w[0]'),
                                      (0x196150, 0x19615C, 30, '0u')))
    source = label_consumer(source, 0x194650, 0x19467C,
                            '    set32(c.r[15], c.r[2].w[0] + c.r[15].w[0]);\n',
                            15, 'c.r[2].w[0] + c.r[15].w[0]')
    return label_consumer(source, 0x1946A4, 0x1946D8,
                          '    set32(c.r[14], ld32((c.r[18].w[0] + 23272u)));\n'
                          '    set32(c.r[15], c.r[15].w[0] + c.r[14].w[0]);\n',
                          2, f'c.r[15].w[0] + {API}branch_selector(c.r[18].w[0])')


def instrument_unit(source, unit):
    if unit == 'unit_002D.cpp':
        source = retire(source, 0x1B447C, 0x1B44D8,
                        'L_001B447C:\n'
                        f'    {API}actor_motion_pending(c);\n'
                        '    c.pc = c.r[31].w[0]; return;\n')
    elif unit == 'unit_0022.cpp':
        source = advance_overlays(source)
    elif unit == 'unit_0023.cpp':
        source = retire(source, 0x18C110, 0x18C428, '')
    elif unit == 'unit_0024.cpp':
        source = start_overlays(source)
        source = event_flow(source, unit)
    elif unit == 'unit_0025.cpp':
        source = retire(source, 0x194B94, 0x194BB8, '')
        source = context_lifetime(source)
        source = event_flow(source, unit)
    elif unit == 'unit_0026.cpp':
        source = field_mode(source)
    return '#include "at1_event_vm.hpp"\n#include "at1_event_state.hpp"\n' + source
