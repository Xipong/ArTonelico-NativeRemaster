#!/usr/bin/env python3
"""Source-bound archive playback plus ADX helpers for other CRI consumers."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
from instrument_card_units import CARD_GATE, CONTROLLER_GATE
from instrument_text_units import inventory
from native_sources import AUDIO_PROJECT_ADAPTERS, AUDIO_RUNTIME_ADAPTERS

ADX_PAIR_AOT_SHA256 = 'bfc80841ee279401972d3ef4e565da307d2326734c0098a56f6199a21d658271'

ADX_PAIR_ELF_SHA256 = '09913dd07d2c09eba9d3925d1f73eae988c571874c920ae6fe6570e05d703e0f'

STEREO_PAIR_AOT_SHA256 = 'ca2d1ed962823d10c1adb22529afc38d8b240c8155de10a3a39c57cbd0b5f043'
STEREO_PAIR_ELF_SHA256 = '493dcbc8bf4c3ec8d17126edaa803594e244778943c0e4c15e14a8a8db844c9d'

MONO_BLOCK_AOT_SHA256 = 'c0a528b43fc19df87bf50ca2c8bea10eb9809f1438cfbae74523f62ef2d49ce6'
MONO_BLOCK_ELF_SHA256 = 'f6660438e26bb456f89d34c45679e5ff4ca0e0db7146b5cc60d69adae5c4b547'

STEREO_BLOCK_AOT_SHA256 = '550ed47893fc51e1299f182a7e1ecbdd6eee7fe6272e96d64d61236aab25a673'
STEREO_BLOCK_ELF_SHA256 = 'eae380a0a21f55f5e3e6269566d7ea928d612cc6e1dd31355ae60f7c5069c947'

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
HOOKS = {
    0x1482D0: (0x27BDFFE0, 'game_play'),
    0x148348: (0x27BDFFB0, 'game_control'),
    0x148628: (0x27BDFFC0, 'game_volume'),
    0x3A7968: (0x27BDFFF0, 'Stop'),
    0x3A7984: (0xDFB00000, 'Stop_return'),
    0x3A7A58: (0x27BDFFF0, 'GetStat'),
    0x3A7A74: (0x0C0E695C, 'GetStat_result_r2'),
    0x3A8770: (0x27BDFFE0, 'SetOutVol'),
    0x3A8798: (0xDFB00000, 'SetOutVol_return'),
    0x3A9428: (0x27BDFFE0, 'SetLpFlg'),
    0x3A9450: (0xDFB00000, 'SetLpFlg_return'),
    0x3A96B0: (0x27BDFFE0, 'Pause'),
    0x3A96D8: (0xDFB00000, 'Pause_return'),
    0x3A7DD8: (0x27BDFFE0, 'GetTime'),
    0x3A7E0C: (0xDFB00000, 'GetTime_return'),
    0x3A81A8: (0x27BDFFF0, 'GetNumSmpl'),
    0x3A81C4: (0x0C0E695C, 'GetNumSmpl_result_r2'),
    0x3A9120: (0x27BDFFF0, 'IsCompleted'),
    0x3A913C: (0x0C0E695C, 'IsCompleted_result_r2'),
    0x3A93C0: (0x27BDFFF0, 'GetLpCnt'),
    0x3A93DC: (0x0C0E695C, 'GetLpCnt_result_r2'),
}
MONO_OWNER = 'unit_0012.cpp'
MONO_HOOKS = {
    0x14801c: 'initialize_native_audio_archives',
    0x1481b0: 'retire_native_archive_sources',
    0x148544: 'prepare_native_archive_cue',
    0x148740: 'retire_completed_native_cues',
}
MONO_SPANS = (
    (0x14801c, 0x1480f4, '749ea9fcaae74297e6bb88287356c84b5229cd7eb17b5b1611d3b5ad5eb22b83', '46ea441f3a1e5c038c7d6e9edc2e49c5bd876618825a992e44da270bee9439dd'),
    (0x1480f4, 0x1481b0, '4f447f3830f5f0c17bd378edd4cb0ca7d8c5be51eae7010a0daa426a0a87bcb0', '5f4f68f29f7b63a561a354173129935dd3542867aed8075e6092b435b15f4d4d'),
    (0x1481b0, 0x14822c, '9cd37a20dd39627e68caf748fed8ced183b80eb95eabb15e86ff7227483eac25', 'd5a8f603f9c973261506edf0e26f9eacb7df0c3aaed8b84681aacac8ea8949b1'),
    (0x14822c, 0x1482d0, '0c3fd205d7628335419b8a924c111b8fe031aa325dab0dda2c07a8656223047d', '93cf38845d84097e443760f83133a6e0d9901a2ddb9e8bb23f7bffcf93ecc53f'),
    (0x1482d0, 0x148348, '746bb63bb51ea8bf6e1e217d53ad85349649aa530573b25e6ed92f0640780b5d', '9fd82cb0a8df74201868b45ae161747c97c5af66c401200fd53f9fcb2744daff'),
    (0x148348, 0x148484, '6c62cc7879baad92f06c8ed368927ab785ae9f1383155aff8ec152703f2ba8a7', '667bed4bac2e9333402ac4c204c78f5b6613b3d55a94fbf527a6a9cbf3f2921b'),
    (0x148544, 0x1485f0, 'dc869cc462a6759134e740a6c23658000238d9865909ed6841db0d875df763ce', '95b2d6ecfc4c612faa343e386bd21011665fa6e5b59bad8d1606758d99a21492'),
    (0x148628, 0x148740, 'f0a2d5dda7a390e085746ce9e53e0942669c98913095e8ac32bdcc9ecfad0f87', '82744eead2a1c6a80a1a054b21e51c56993bd6b5f7e9ff092a32bbd43224b02a'),
    (0x148740, 0x1487f0, '5925ab5d5a4aa678d1f37ef0b11478a81fb19f784599b3f47402e651f6591689', '8bebb6582d73f83fcb5927f281510feefb1d8085d4fea9a18af60aae146aa3a8'),
)
SEQUENCE_SPANS = {
    'unit_0002.cpp': (
        (0x108c30, 0x108d20, 'omit_sound_module',
         'a1e127f9a7dfdf2a001e8e9c21ddddfc58dd80e9ea57fc11cc8399d2b75e8ec3',
         '2d7c2747e69c8ab21c181843fd3d8b8a678d51793da1b10d170dfb7df9ed5ab6'),
    ),
    'unit_0010.cpp': (
        (0x1437b8, 0x1437cc, 'initialize',
         '60e599693569861afbbd92ea570b8c3a2aaf3f433bef7f5a31dfff89cbf08b5d',
         'f9497dfd0dceb44ffecca7df5ef6154fb0f43bf19a4ae53fa6ad95a284b41685'),
        (0x143800, 0x143864, 'initialize_sound',
         '5c4c4e4347ed1c934167d4aa98ed88e94d1feffc74c2411f44b222b56feadc04',
         'd5efc0fc559ba4bc6adc58baa5c7b45b2e45fa6f1be3db13858b077312a74a4e'),
        (0x143864, 0x1438a8, 'clear_reverb_work',
         '4d0d1a099b16590379805b0ff50936493c98b5c6b15edb4da8b6cd50338f0aeb',
         '36604aff905056030bd9074b1659eb699230b6293c6b2068d60177131f890448'),
        (0x1438a8, 0x1439c8, None,
         '716c5775384fee59e0fab2ab975288d4f10ea4def726358bcc52201269cd2e8e',
         'e92bc36a83fb838408b397503d5afa330c7ae3caf0c88ca95c8d67f16cdaad58'),
        (0x143a1c, 0x143a58, 'await_voice_transfers',
         'b37e09c83476e96ffc486e5807b899aff61f5ea18b296581c4ec00c802c544d4',
         'bd0d25a15eefe16fa115111d7881e816646abd316e1a11170d8ad93f622ff2fb'),
    ),
    'unit_0013.cpp': (
        (0x14c950, 0x14ca60, 'begin_movie',
         '54295a44c69fe981c461b18a8daf9d28c1482c23babbb735f37a11d5600ffe52',
         '6ab9c45cf5586f1a48f42d071501ae930f7c4143bffd162f2ab21c1e2b70d796'),
        (0x14ca60, 0x14ca80, 'end_movie',
         '4dc06d284e1e19d2f218e6e93723a68d0c4acf7a48412e7914fdd08d591a27ff',
         '5f781aa4462196469e0748ff706baac73ab58d6634e14f6b7306565c7178cb53'),
    ),
    'unit_0097.cpp': (
        (0x35c120, 0x35c9a0, None,
         '4721684845ee984683d63f8b3b7b5c69f706a8bcfd06b8d7364c293389992072',
         '26a63c2980e64fa93f26f90027d0d1e4df3313d9d470075ac420c28e121ca128'),
    ),
    'unit_0011.cpp': (
        (0x1448e4, 0x144a0c, 'initialize_bgm',
         '6a2df111b46d0f327d9b67db793ac0283dfe321cb0701d6e52cb9178c5cfba00',
         'bb44fa2374358a62f0842496ffe365e42c646631dd6b1e67167027872d74451e'),
        (0x144a9c, 0x144de0, 'load_bgm_instruments',
         '51688dd290eb722f35cb3ee9b916fe285469f093f815dc7d75a3149bc03ac1d0',
         'b34bdac5fdb1b7233a6976a66bebfaf993a0d4be0a933e1ea0c44f00942f1257'),
        (0x144f3c, 0x145048, 'attach_bgm_instruments',
         'e84ee45e05f410c5633dfc21839d04ec22f3c01905e2a8a9c684dba7f8eafcc5',
         '776752675f270c9b62e1f38eb5a4619aa96bee03f8da668fb333564db9e4bd4c'),
        (0x145088, 0x1451e4, 'prepare_bgm',
         'a73458dd0aa69d0e5c0efe503c49fca091ccf9840221a6238daf4459a64cbbcc',
         'da3b63f1f1898e035ca90d27e8e4bfe791ef2e1988452c4bb88e07c1800b4129'),
        (0x1451e4, 0x1452ac, 'play_bgm',
         'f880414e3e0284a956e6550d3704c2d3a576928708864fab5bf3e395332339a5',
         '2aeba72eb20bb356bd5480958217f03064465c29d0d3074b8fcbaab83cfb0d59'),
        (0x145d7c, 0x145de8, 'bind_current_bgm',
         '20895b96e5108a2f106d32da1e7d41b2cb4297e4fe537fa50389086595f242f1',
         '463a16979a99c2ef7144df4fabdca7adbab20e49a9aee98332265500ea56828b'),
        (0x145f44, 0x146108, 'initialize_effects',
         '296e4e8226c4f7411a51c3408d214aac4df6d3594e04b2b05d6bdf6ee5671f36',
         'c3a531b7b95d004e940e8ac602aa714d71dc150344b7040192e2ee7f9cd3bebc'),
        (0x146414, 0x1466f0, 'load_effect_instruments',
         '1c2a3bb3333dc151b4b56048f19f96fd485086627d624de60e82d58bf079a058',
         '33b2bafce6cbbd9e82c65435ab34b03991bc728bd0987790a76b68e0df4a8736'),
        (0x1466f0, 0x146804, 'attach_effect_instruments',
         'b897da76baa16b4cf49856578f30b758399fbff275fe06fb4e42afdf1f648eb2',
         '1b035aaae0bd9c4279941738e9cd0e6f516512f6549bf185d108bcb299518eec'),
        (0x146fd0, 0x147008, 'preload_effect',
         '5589f03387bb4308c13b1f8cc111f1923d9dcbacb061fca683716424879c620e',
         '57b73f50f25da5629b570a54156a8d04af0ba53843fe966c0c35d22be6cde579'),
        (0x147008, 0x147040, 'preload_environment',
         'bdf34a807174b514468b504d6d430584409f89a3fd8d7444aa29060261718c63',
         '6d22898dbf72ca68831233aa994b9de945de1d8b92ae7b6bddcb56fe69885201'),
        (0x147510, 0x147614, 'prepare_effect',
         '6993869e80d8d5845d26e38d6e109d95bc67be24611d032c951e04c62a119ef8',
         '91220f15869026a42cdebc6a087446095570accaa89484ff49a47ae2b7fb5ea1'),
        (0x147638, 0x147724, 'play_effect',
         '016781c972922a27d32d200c9d29ccc454b0f0484aa1b3ea0938fda1a04f1d76',
         'e0721fcc4867d55b155a35c62d3204f30b64ed567dae16c1cfc748a6b5e269ea'),
        (0x147724, 0x14776c, 'stop_effect',
         'a68519f85889cc4bb958bbed0f1ddc6c51f23d9c9f1e0a28425de341183c7e96',
         '4a9b5b4a1e49cc9cc3140995e8445123781578c6ba643c0d7e7ae146fafe8dbb'),
        (0x14776c, 0x1477e4, 'set_effect_parameters',
         '1c56d8a89c3788afbb767956db202754eb6cb5ec706a6977357e0db17fb6b2cb',
         '24382c283c6aaf7b65e69854cdc176c7aa7cb2bc07880244d890005b13b018eb'),
        (0x1477e4, 0x14791c, 'attach_environment_music',
         '4d5cd34f20c56b389c1a10004161b698e7c607f5573947508238241250fcc16f',
         'bf366ac719f27e6cf865d04a28cb38774577746b87b9a00f91c5da9ec148bb3c'),
    ),
    'unit_0012.cpp': (
        (0x1487f0, 0x148894, None,
         '07b2d543ec9f6c801d28e038e26d21e396c2110215677ea098467b8d4340b476',
         '975d0907bd6bf808a69a67a809a88a77f6ff2f766ee212d33bd0fd2783c5c54a'),
        (0x148894, 0x148a24, 'command',
         'cd574ed1f9734d7d78a3e5eeccc2ab65e1c05c2bdf7dccdf9a53a5892090734d',
         'f17a74c4a3b2c7dfc3ba7b072d6d6ab5e82686e1b70198af31954b5795e305c8'),
    ),
}
NATIVE_SOUND_DRIVERS = ('sdrdrv', 'modmidi', 'modsein', 'modsesq', 'modhsyn', 'ezmidi')
SOUND_CONTROL = {'omit_sound_module', 'initialize_sound', 'clear_reverb_work', 'await_voice_transfers',
                 'begin_movie', 'end_movie'}
AUDIO_ADAPTERS = (*('native/' + name for name in AUDIO_PROJECT_ADAPTERS),
                  *('upstream/runtime/' + name for name in AUDIO_RUNTIME_ADAPTERS))


def sha(b):
    return hashlib.sha256(b).hexdigest()


def mono_span(source, start, end):
    a, b = f'L_{start:08X}:\n', f'L_{end:08X}:\n'
    if source.count(a) != 1 or source.count(b) != 1:
        raise ValueError(f'native mono audio source span drift at {start:08X}')
    return source[source.index(a):source.index(b)]


def authenticate_sequences(source, owners, elf):
    for (lo, hi, _, aot, code) in owners:
        current = mono_span(source, lo, hi)
        if lo == 0x108c30:
            label = f'L_{lo:08X}:\n'
            controller = label + CONTROLLER_GATE
            previous = next((prefix for prefix in (controller + CARD_GATE, controller)
                             if current.startswith(prefix)), None)
            if previous is not None:
                current = label + current[len(previous):]
        if sha(current.encode()) != aot or sha(elf[lo-0xff000:hi-0xff000]) != code:
            raise ValueError(f'native sampled audio retail owner drift at {lo:08X}')
    for slot, driver in enumerate(NATIVE_SOUND_DRIVERS, 6):
        ptr = struct.unpack_from('<I', elf, 0x40bD98-0xff000+4*slot)[0]
        name = driver.encode() + b'\x00'
        if elf[ptr-0xff000:ptr-0xff000+len(name)] != name:
            raise ValueError('native sound IOP driver roster drift')


def instrument_sequences(name, source, elf):
    owners = SEQUENCE_SPANS[name]
    authenticate_sequences(source, owners, elf)
    exits = {'initialize': (0x1437cc, '()'), 'bind_current_bgm': (0x145de8, '(c)')}
    retired = set()
    records = {}
    labels = r'^L_([A-F0-9]{8})(?=:)'
    for start, end, function, _, _ in owners:
        old = mono_span(source, start, end)
        label = f'L_{start:08X}:\n'
        namespace = 'ps2::at1_sound_control::' if function in SOUND_CONTROL else 'ps2::at1_sequence_source::'
        if function == 'omit_sound_module':
            gate = ('    if (c.r[4].w[0] >= 6u && c.r[4].w[0] <= 11u) { '
                    f'{namespace}{function}(c); return; }}\n')
            new = old.replace(label, label + gate, 1)
        elif function == 'begin_movie':
            prefix = old[:old.index('    set32(c.r[4], 0u + 1u);\n')]
            movie_call = old[old.index('    set32(c.r[14], 0u + 20u);\n'):]
            new = prefix + f'    {namespace}{function}();\n    c.budget -= 2;\n' + movie_call
        elif function == 'end_movie':
            new = label + f'    {namespace}{function}();\n'
        elif function in SOUND_CONTROL:
            new = label + f'    {namespace}{function}(c);\n    return;\n'
        elif function in exits:
            target, args = exits[function]
            new = label + f'    {namespace}{function}{args};\n    goto L_{target:08X};\n'
        elif function is None:
            new = ''
        else:
            new = label + f'    {namespace}{function}(c);\n    c.pc = c.r[31].w[0];\n    return;\n'
        retired.update(set(re.findall(labels, old, re.M)) - set(re.findall(labels, new, re.M)))
        source = source.replace(old, new, 1)
        if function:
            records[f'{start:08X}'] = {'file': name, 'name': function,
                                       'source_instruction': f'{struct.unpack_from("<I", elf, start-0xff000)[0]:08X}'}
    switch = r'^    case (\d+)u: goto L_([A-F0-9]{8});\n'
    entries = {m[1] for m in re.finditer(switch, source, re.M) if m[2] in retired}
    source = re.sub(switch, lambda m: '' if m[2] in retired else m[0], source, flags=re.M)
    if retired.intersection(re.findall(r'goto L_([A-F0-9]{8});', source)):
        raise ValueError('live audio branch reaches retired sampled sequence transport')
    table = re.search(r'(const std::uint16_t entries_' + name[5:9] + r'\[4096\] = \{)(.*?)(\n\};)', source, re.S)
    if not table or not entries.issubset(re.findall(r'\b\d+\b', table[2])):
        raise ValueError('native sampled audio continuation table drift')
    updated = re.sub(r'\b\d+\b', lambda m: '0' if m[0] in entries else m[0], table[2])
    names = {function for _, _, function, _, _ in owners if function}
    include = '#include "at1_sequence_source.hpp"\n' if names - SOUND_CONTROL else ''
    if names & SOUND_CONTROL:
        include += '#include "at1_sound_control.hpp"\n'
    return include + source[:table.start(2)] + updated + source[table.end(2):], records, retired


def mono_volume_lut(elf):
    table = elf[0x8EF350-0xFF000:0x8F02F0-0xFF000]
    if sha(table) != 'ba7a4e40b40741d52daddb3e80bf6c55d0ddcf93df46580ba6de9ad8c5e9c138':
        raise ValueError('native mono audio retail volume table drift')
    return table


def validate_mono(source, elf):
    for lo, hi, aot, code in MONO_SPANS:
        if sha(mono_span(source, lo, hi).encode()) != aot or sha(elf[lo-0xff000:hi-0xff000]) != code:
            raise ValueError(f'native mono audio retail owner drift at {lo:08X}')
    table = elf[0x591070-0xff000:0x5910d0-0xff000]
    if sha(table) != 'a7073ebb1a30a5cbadbcba5ca2b6060433994b963edb6c70fdd4c25b41b27ee7':
        raise ValueError('native mono audio archive roster drift')
    roles = elf[0x5910d0-0xff000:0x5910d0-0xff000+242]
    if sha(roles) != 'ce168e4bdb84906c41659f1af7e0d116a2a7fa6e87816f349e72d0f8b9a8893a':
        raise ValueError('native music cue role table drift')
    mono_volume_lut(elf)
    for lo, hi, digest in (
            (0x3B7AB0, 0x3B7AF8, '7480e8280cdce23bbc7009b012eb032b8fb02cebe95c2d152579b85a081f8eff'),
            (0x3B7CA4, 0x3B7CE4, '615dbf7727a045d924ba47f11469e0e3bd0b25dd4d7551f1021a87e16d50f3b9'),
            (0x3B9180, 0x3B91C0, '1e08ad12e0f6eee68018df3bb78d3d05fdee19486a26215914d71ea308ef578e')):
        if sha(elf[lo-0xFF000:hi-0xFF000]) != digest:
            raise ValueError(f'native mono audio retail volume publisher drift at {lo:08X}')


def instrument_mono(source):
    retired = set()

    def replace(start, end, call, observe=False):
        nonlocal source
        previous = mono_span(source, start, end)
        trace = f'    ps2::at1_native_music::observe(c, 0x{start:08X}u);\n' if observe else ''
        current = f'L_{start:08X}:\n' + trace + f'    ps2::at1_mono_audio::{call};\n'
        if not observe and call != 'prefetch(c)':
            current += '    c.pc = c.r[31].w[0];\n'
        current += '    return;\n'
        expression = r'^L_[A-F0-9]{8}(?=:)'
        retired.update(set(re.findall(expression, previous, re.M)) -
                       set(re.findall(expression, current, re.M)))
        source = source.replace(previous, current, 1)

    replace(0x14801c, 0x1481b0, 'initialize()')
    replace(0x1481b0, 0x1482d0, 'reset()')
    replace(0x1482d0, 0x148348, 'start(c)', observe=True)
    replace(0x148348, 0x148484, 'control(c)', observe=True)
    replace(0x148544, 0x1485f0, 'prefetch(c)')
    replace(0x148628, 0x148740, 'volume(c)', observe=True)
    replace(0x148740, 0x1487f0, 'heartbeat()')
    retired_entries = {m[1] for m in re.finditer(r'^    case (\d+)u: goto (L_[A-F0-9]{8});\n', source, re.M)
                       if m[2] in retired}
    source = re.sub(r'^    case (\d+)u: goto (L_[A-F0-9]{8});\n',
                    lambda m: '' if m[2] in retired else m[0], source, flags=re.M)
    if retired.intersection(re.findall(r'goto (L_[A-F0-9]{8});', source)):
        raise ValueError('live audio branch reaches retired mono transport')
    table = re.search(r'(const std::uint16_t entries_0012\[4096\] = \{)(.*?)(\n\};)', source, re.S)
    if not table or not retired_entries.issubset(re.findall(r'\b\d+\b', table[2])):
        raise ValueError('native mono audio continuation table drift')
    updated = re.sub(r'\b\d+\b', lambda m: '0' if m[0] in retired_entries else m[0], table[2])
    source = source[:table.start(2)] + updated + source[table.end(2):]
    return '#include "at1_mono_audio.hpp"\n' + source


def first_instruction(word):
    if word >> 16 == 0x27BD:
        return f'set32(c.r[29], c.r[29].w[0] - {65536-(word & 65535)}u);'
    if word == 0x0C0E695C:
        return 'c.budget -= 2;'
    return 'c.r[16].d[0] = ld64((c.r[29].w[0]));'


def snapshot(folder, elf):
    data = Path(elf).read_bytes()
    if sha(data) != ELF_SHA256:
        raise ValueError('unsupported actual ELF')
    for pc, (word, _) in HOOKS.items():
        if struct.unpack_from('<I', data, pc-0xFF000)[0] != word:
            raise ValueError('source instruction drift')
    if sha(data[0x3bfeb8-0xff000:0x3bff68-0xff000]) != ADX_PAIR_ELF_SHA256:
        raise ValueError('ADX pair instruction drift')
    if sha(data[0x3c04e8-0xff000:0x3c0658-0xff000]) != STEREO_PAIR_ELF_SHA256:
        raise ValueError('stereo ADX pair instruction drift')
    if sha(data[0x3bfe58-0xff000:0x3bff7c-0xff000]) != MONO_BLOCK_ELF_SHA256:
        raise ValueError('mono ADX block instruction drift')
    if sha(data[0x3c0418-0xff000:0x3c0674-0xff000]) != STEREO_BLOCK_ELF_SHA256:
        raise ValueError('stereo ADX block instruction drift')
    # Source .data table: ordinal 0 really is STREAM, 1 is SSE; not display titles.
    if struct.unpack_from('<I', data, 0x591070-0xFF000)[0] != 0x98DD58:
        raise ValueError('source AFS table drift')
    validate_mono((Path(folder) / MONO_OWNER).read_text(encoding='utf-8'), data)
    for name, spans in SEQUENCE_SPANS.items():
        authenticate_sequences((Path(folder) / name).read_text(encoding='utf-8'), spans, data)
    return {'format': 'at1-audio-input-v1', 'elf_sha256': sha(data), 'files': inventory(folder)}


def instrument(folder, output, elf, binding):
    folder, output = Path(folder), Path(output)
    if output.exists() or output.is_symlink():
        raise ValueError('existing output refused')
    if output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('input/output overlap')
    if binding != snapshot(folder, elf):
        raise ValueError('source/generated binding drift')
    files = {name: (folder/name).read_bytes() for name in binding['files']}
    if {n: sha(b) for n, b in files.items()} != binding['files']:
        raise ValueError('input changed during copy')
    if any(b'at1_native_music' in b for b in files.values()):
        raise ValueError('already instrumented')
    # Validate the whole block before inserting its nested pair hook.
    original = files['unit_00AF.cpp'].decode('utf-8')
    block_start = 'L_003BFE58:\n'
    block_end = '    set32(c.r[10], c.r[10].w[0] + 1u);\n'
    if original.count(block_start) != 1:
        raise ValueError('mono ADX block label missing/duplicated')
    block_body = original.split(block_start,1)[1].split(block_end,1)[0]
    if sha(block_body.encode()) != MONO_BLOCK_AOT_SHA256:
        raise ValueError('mono ADX block generated source drift')
    stereo_original = files['unit_00B0.cpp'].decode('utf-8')
    stereo_start = 'L_003C0418:\n'
    stereo_end = '    set32(c.r[6], ld32((c.r[29].w[0] + 20u)));\n'
    if stereo_original.count(stereo_start) != 1:
        raise ValueError('stereo ADX block label missing/duplicated')
    stereo_body = stereo_original.split(stereo_start,1)[1].split(stereo_end,1)[0]
    if sha(stereo_body.encode()) != STEREO_BLOCK_AOT_SHA256:
        raise ValueError('stereo ADX block generated source drift')
    hooks = {}
    for pc, (word, name) in HOOKS.items():
        label = f'L_{pc:08X}:\n'
        found = [(n, b) for n, b in files.items() if re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', n) and label.encode() in b]
        if len(found) != 1 or found[0][1].count(label.encode()) != 1:
            raise ValueError('missing/duplicate hook label '+label.strip())
        n, raw = found[0]
        text = raw.decode('utf-8')
        # Other owners may have inserted a void probe; retain it, never skip it.
        after = text.split(label, 1)[1]
        after = re.sub(r'^    probe\(c, 0x'+f'{pc:08X}'+r'u\);\n', '', after, count=1)
        if not after.startswith('    '+first_instruction(word)+'\n'):
            raise ValueError('generated first instruction drift '+label.strip())
        text = text.replace(label, label+f'    ps2::at1_native_music::observe(c, 0x{pc:08X}u);\n', 1)
        if '#include "at1_native_music.hpp"' not in text:
            if not text.startswith('#include "units.hpp"\n'):
                raise ValueError('generated include drift')
            text = '#include "at1_native_music.hpp"\n'+text
        files[n] = text.encode()
        hooks[f'{pc:08X}'] = {'file': n, 'name': name, 'source_instruction': f'{word:08X}'}
    name = 'unit_00AF.cpp'
    text = files[name].decode('utf-8')
    start, end = 'L_003BFEB8:\n', 'L_003BFF68:\n'
    if text.count(start) != 1 or text.count(end) != 1:
        raise ValueError('ADX pair labels missing/duplicated')
    body = text.split(start, 1)[1].split(end, 1)[0]
    if sha(body.encode()) != ADX_PAIR_AOT_SHA256:
        raise ValueError('ADX pair generated source drift')
    text = text.replace(start + body, start +
        '    ps2::at1_native_music::decode_adx_pair(c);\n    goto L_003BFF68;\n'
        'L_003BFF00:\n    ps2::at1_native_music::finish_adx_pair(c);\n', 1)
    if '#include "at1_native_music.hpp"' not in text:
        text = '#include "at1_native_music.hpp"\n' + text
    files[name] = text.encode()
    hooks['003BFEB8'] = {'file': name, 'name': 'native_adx_pair',
                        'source_sha256': ADX_PAIR_ELF_SHA256,
                        'generated_sha256': ADX_PAIR_AOT_SHA256}
    text = files['unit_00AF.cpp'].decode('utf-8')
    tail = 'L_003BFF68:\n'
    if text.count(tail) != 1:
        raise ValueError('mono ADX tail missing/duplicated')
    before, after = text.split(tail,1)
    if block_end not in after:
        raise ValueError('mono ADX block continuation missing')
    after = after.replace(block_end, 'AT1_ADX_MONO_BLOCK_DONE:\n'+block_end,1)
    text = (before+tail+after).replace(block_start,block_start+
        '    if (ps2::at1_native_music::decode_adx_mono_block(c)) goto AT1_ADX_MONO_BLOCK_DONE;\n',1)
    files['unit_00AF.cpp'] = text.encode()
    hooks['003BFE58'] = {'file':'unit_00AF.cpp','name':'native_adx_mono_block',
                        'source_sha256':MONO_BLOCK_ELF_SHA256,
                        'generated_sha256':MONO_BLOCK_AOT_SHA256}
    name = 'unit_00B0.cpp'
    text = files[name].decode('utf-8')
    start, end = 'L_003C04E8:\n', 'L_003C0658:\n'
    if text.count(start) != 1 or text.count(end) != 1:
        raise ValueError('stereo ADX pair labels missing/duplicated')
    body = text.split(start, 1)[1].split(end, 1)[0]
    if sha(body.encode()) != STEREO_PAIR_AOT_SHA256:
        raise ValueError('stereo ADX pair generated source drift')
    text = text.replace(start + body, start +
        '    ps2::at1_native_music::decode_adx_stereo_pair(c);\n    goto L_003C0658;\n'
        'L_003C04EC:\n    ps2::at1_native_music::decode_adx_stereo_payload(c);\n', 1)
    if '#include "at1_native_music.hpp"' not in text:
        text = '#include "at1_native_music.hpp"\n' + text
    files[name] = text.encode()
    hooks['003C04E8'] = {'file': name, 'name': 'native_adx_stereo_pair',
                        'source_sha256': STEREO_PAIR_ELF_SHA256,
                        'generated_sha256': STEREO_PAIR_AOT_SHA256}
    text = files['unit_00B0.cpp'].decode('utf-8')
    tail = 'L_003C0658:\n'
    if text.count(tail) != 1:
        raise ValueError('stereo ADX tail missing/duplicated')
    before, after = text.split(tail,1)
    if stereo_end not in after:
        raise ValueError('stereo ADX block continuation missing')
    after = after.replace(stereo_end,'AT1_ADX_STEREO_BLOCK_DONE:\n'+stereo_end,1)
    text = (before+tail+after).replace(stereo_start,stereo_start+
        '    if (ps2::at1_native_music::decode_adx_stereo_block(c)) goto AT1_ADX_STEREO_BLOCK_DONE;\n',1)
    files['unit_00B0.cpp'] = text.encode()
    hooks['003C0418'] = {'file':'unit_00B0.cpp','name':'native_adx_stereo_block',
                        'source_sha256':STEREO_BLOCK_ELF_SHA256,
                        'generated_sha256':STEREO_BLOCK_AOT_SHA256}
    files[MONO_OWNER] = instrument_mono(files[MONO_OWNER].decode()).encode()
    elf_data = Path(elf).read_bytes()
    hooks.update({f'{pc:08X}': {'file': MONO_OWNER, 'name': name,
                              'source_instruction': f'{struct.unpack_from("<I", elf_data, pc-0xff000)[0]:08X}'}
                  for pc, name in MONO_HOOKS.items()})
    retired = set()
    for name in SEQUENCE_SPANS:
        result, translated, removed = instrument_sequences(name, files[name].decode(), elf_data)
        files[name] = result.encode()
        hooks.update(translated)
        retired.update(removed)
    retired_pc = re.compile(rb'c\.pc = 0x(' + b'|'.join(pc.encode() for pc in sorted(retired)) + rb')u')
    for name, compiled in files.items():
        if name.startswith('unit_') and retired_pc.search(compiled):
            raise ValueError(f'live audio caller reaches a retired sequence continuation in {name}')
    project = Path(__file__).resolve().parents[1]
    result = {'format': 'at1-audio-native-block-v8', 'input': binding, 'hooks': hooks,
              'instrumenter_sha256': sha(Path(__file__).read_bytes()),
              'adapter_sources': {name: sha((project/name).read_bytes()) for name in AUDIO_ADAPTERS},
              'files': {n: sha(b) for n, b in files.items()}}
    output.parent.mkdir(parents=True, exist_ok=True)
    output.mkdir()
    try:
        for n, b in files.items():
            with (output/n).open('xb') as f:
                f.write(b)
        (output/'at1-audio-instrumentation.json').write_text(json.dumps(result, indent=2)+'\n')
    except BaseException:
        shutil.rmtree(output)  # only our newly-created destination
        raise
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('operation', choices=('snapshot', 'apply'))
    ap.add_argument('--input', type=Path, required=True)
    ap.add_argument('--elf', type=Path, required=True)
    ap.add_argument('--binding', type=Path, required=True)
    ap.add_argument('--output', type=Path)
    a = ap.parse_args()
    if a.operation == 'snapshot':
        with a.binding.open('x') as f:
            json.dump(snapshot(a.input, a.elf), f, indent=2)
    else:
        if a.output is None:
            ap.error('apply requires --output')
        result = instrument(a.input, a.output, a.elf, json.loads(a.binding.read_text()))
        print(json.dumps({'hooks': len(result['hooks']), 'output_files': len(result['files'])}))


if __name__ == '__main__':
    main()

