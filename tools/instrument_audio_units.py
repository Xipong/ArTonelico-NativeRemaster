#!/usr/bin/env python3
"""Source-bound archive playback plus ADX helpers for other CRI consumers."""
from __future__ import annotations
import json
from pathlib import Path
import re
import struct
from instrument_card_units import CARD_GATE, CONTROLLER_GATE
from native_sources import AUDIO_PROJECT_ADAPTERS, AUDIO_RUNTIME_ADAPTERS
from aot_stage import (AotProducer, ELF_SHA256, bound_stage_cli, file_hashes, read_inputs,
                       require_retail_elf, retire_dispatch_entries, sha, skip_probe, source_sites)

ADX_PAIR_AOT_SHA256 = 'bfc80841ee279401972d3ef4e565da307d2326734c0098a56f6199a21d658271'

ADX_PAIR_ELF_SHA256 = '09913dd07d2c09eba9d3925d1f73eae988c571874c920ae6fe6570e05d703e0f'

STEREO_PAIR_AOT_SHA256 = 'ca2d1ed962823d10c1adb22529afc38d8b240c8155de10a3a39c57cbd0b5f043'
STEREO_PAIR_ELF_SHA256 = '493dcbc8bf4c3ec8d17126edaa803594e244778943c0e4c15e14a8a8db844c9d'

MONO_BLOCK_AOT_SHA256 = 'c0a528b43fc19df87bf50ca2c8bea10eb9809f1438cfbae74523f62ef2d49ce6'
MONO_BLOCK_ELF_SHA256 = 'f6660438e26bb456f89d34c45679e5ff4ca0e0db7146b5cc60d69adae5c4b547'

STEREO_BLOCK_AOT_SHA256 = '550ed47893fc51e1299f182a7e1ecbdd6eee7fe6272e96d64d61236aab25a673'
STEREO_BLOCK_ELF_SHA256 = 'eae380a0a21f55f5e3e6269566d7ea928d612cc6e1dd31355ae60f7c5069c947'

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
    (0x14801c, 0x1480f4, '749ea9fcaae74297e6bb88287356c84b5229cd7eb17b5b1611d3b5ad5eb22b83'),
    (0x1480f4, 0x1481b0, '4f447f3830f5f0c17bd378edd4cb0ca7d8c5be51eae7010a0daa426a0a87bcb0'),
    (0x1481b0, 0x14822c, '9cd37a20dd39627e68caf748fed8ced183b80eb95eabb15e86ff7227483eac25'),
    (0x14822c, 0x1482d0, '0c3fd205d7628335419b8a924c111b8fe031aa325dab0dda2c07a8656223047d'),
    (0x1482d0, 0x148348, '746bb63bb51ea8bf6e1e217d53ad85349649aa530573b25e6ed92f0640780b5d'),
    (0x148348, 0x148484, '6c62cc7879baad92f06c8ed368927ab785ae9f1383155aff8ec152703f2ba8a7'),
    (0x148544, 0x1485f0, 'dc869cc462a6759134e740a6c23658000238d9865909ed6841db0d875df763ce'),
    (0x148628, 0x148740, 'f0a2d5dda7a390e085746ce9e53e0942669c98913095e8ac32bdcc9ecfad0f87'),
    (0x148740, 0x1487f0, '5925ab5d5a4aa678d1f37ef0b11478a81fb19f784599b3f47402e651f6591689'),
)
SEQUENCE_SPANS = {
    'unit_0002.cpp': (
        (0x108c30, 0x108d20, 'omit_sound_module',
         'a1e127f9a7dfdf2a001e8e9c21ddddfc58dd80e9ea57fc11cc8399d2b75e8ec3'),
    ),
    'unit_0010.cpp': (
        (0x1437b8, 0x1437cc, 'initialize',
         '60e599693569861afbbd92ea570b8c3a2aaf3f433bef7f5a31dfff89cbf08b5d'),
        (0x143800, 0x143864, 'initialize_sound',
         '5c4c4e4347ed1c934167d4aa98ed88e94d1feffc74c2411f44b222b56feadc04'),
        (0x143864, 0x1438a8, 'clear_reverb_work',
         '4d0d1a099b16590379805b0ff50936493c98b5c6b15edb4da8b6cd50338f0aeb'),
        (0x1438a8, 0x1439c8, None,
         '716c5775384fee59e0fab2ab975288d4f10ea4def726358bcc52201269cd2e8e'),
        (0x143a1c, 0x143a58, 'await_voice_transfers',
         'b37e09c83476e96ffc486e5807b899aff61f5ea18b296581c4ec00c802c544d4'),
    ),
    'unit_0013.cpp': (
        (0x14c950, 0x14ca60, 'begin_movie',
         '54295a44c69fe981c461b18a8daf9d28c1482c23babbb735f37a11d5600ffe52'),
        (0x14ca60, 0x14ca80, 'end_movie',
         '4dc06d284e1e19d2f218e6e93723a68d0c4acf7a48412e7914fdd08d591a27ff'),
    ),
    'unit_0097.cpp': (
        (0x35c120, 0x35c9a0, None,
         '4721684845ee984683d63f8b3b7b5c69f706a8bcfd06b8d7364c293389992072'),
    ),
    'unit_0011.cpp': (
        (0x1448e4, 0x144a0c, 'initialize_bgm',
         '6a2df111b46d0f327d9b67db793ac0283dfe321cb0701d6e52cb9178c5cfba00'),
        (0x144a9c, 0x144de0, 'load_bgm_instruments',
         '51688dd290eb722f35cb3ee9b916fe285469f093f815dc7d75a3149bc03ac1d0'),
        (0x144f3c, 0x145048, 'attach_bgm_instruments',
         'e84ee45e05f410c5633dfc21839d04ec22f3c01905e2a8a9c684dba7f8eafcc5'),
        (0x145088, 0x1451e4, 'prepare_bgm',
         'a73458dd0aa69d0e5c0efe503c49fca091ccf9840221a6238daf4459a64cbbcc'),
        (0x1451e4, 0x1452ac, 'play_bgm',
         'f880414e3e0284a956e6550d3704c2d3a576928708864fab5bf3e395332339a5'),
        (0x145d7c, 0x145de8, 'bind_current_bgm',
         '20895b96e5108a2f106d32da1e7d41b2cb4297e4fe537fa50389086595f242f1'),
        (0x145f44, 0x146108, 'initialize_effects',
         '296e4e8226c4f7411a51c3408d214aac4df6d3594e04b2b05d6bdf6ee5671f36'),
        (0x146414, 0x1466f0, 'load_effect_instruments',
         '1c2a3bb3333dc151b4b56048f19f96fd485086627d624de60e82d58bf079a058'),
        (0x1466f0, 0x146804, 'attach_effect_instruments',
         'b897da76baa16b4cf49856578f30b758399fbff275fe06fb4e42afdf1f648eb2'),
        (0x146fd0, 0x147008, 'preload_effect',
         '5589f03387bb4308c13b1f8cc111f1923d9dcbacb061fca683716424879c620e'),
        (0x147008, 0x147040, 'preload_environment',
         'bdf34a807174b514468b504d6d430584409f89a3fd8d7444aa29060261718c63'),
        (0x147510, 0x147614, 'prepare_effect',
         '6993869e80d8d5845d26e38d6e109d95bc67be24611d032c951e04c62a119ef8'),
        (0x147638, 0x147724, 'play_effect',
         '016781c972922a27d32d200c9d29ccc454b0f0484aa1b3ea0938fda1a04f1d76'),
        (0x147724, 0x14776c, 'stop_effect',
         'a68519f85889cc4bb958bbed0f1ddc6c51f23d9c9f1e0a28425de341183c7e96'),
        (0x14776c, 0x1477e4, 'set_effect_parameters',
         '1c56d8a89c3788afbb767956db202754eb6cb5ec706a6977357e0db17fb6b2cb'),
        (0x1477e4, 0x14791c, 'attach_environment_music',
         '4d5cd34f20c56b389c1a10004161b698e7c607f5573947508238241250fcc16f'),
    ),
    'unit_0012.cpp': (
        (0x1487f0, 0x148894, None,
         '07b2d543ec9f6c801d28e038e26d21e396c2110215677ea098467b8d4340b476'),
        (0x148894, 0x148a24, 'command',
         'cd574ed1f9734d7d78a3e5eeccc2ab65e1c05c2bdf7dccdf9a53a5892090734d'),
    ),
}
SOUND_CONTROL = {'omit_sound_module', 'initialize_sound', 'clear_reverb_work', 'await_voice_transfers',
                 'begin_movie', 'end_movie'}
AUDIO_ADAPTERS = (*('native/' + name for name in AUDIO_PROJECT_ADAPTERS),
                  *('upstream/runtime/' + name for name in AUDIO_RUNTIME_ADAPTERS))


def mono_span(source, start, end):
    a, b = f'L_{start:08X}:\n', f'L_{end:08X}:\n'
    if source.count(a) != 1 or source.count(b) != 1:
        raise ValueError(f'native mono audio source span drift at {start:08X}')
    return source[source.index(a):source.index(b)]


def authenticate_sequences(source, owners, elf):
    require_retail_elf(elf)
    for lo, hi, _, aot in owners:
        current = mono_span(source, lo, hi)
        if lo == 0x108c30:
            label = f'L_{lo:08X}:\n'
            controller = label + CONTROLLER_GATE
            previous = next((prefix for prefix in (controller + CARD_GATE, controller)
                             if current.startswith(prefix)), None)
            if previous is not None:
                current = label + current[len(previous):]
        if sha(current.encode()) != aot:
            raise ValueError(f'native sampled audio retail owner drift at {lo:08X}')


def instrument_sequences(name, source, elf):
    owners = SEQUENCE_SPANS[name]
    authenticate_sequences(source, owners, elf)
    exits = {'initialize': (0x1437cc, '()'), 'bind_current_bgm': (0x145de8, '(c)')}
    retired = set()
    records = {}
    labels = r'^L_([A-F0-9]{8})(?=:)'
    for start, end, function, _ in owners:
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
    source = retire_dispatch_entries(source, name[5:9], retired)
    names = {function for _, _, function, _ in owners if function}
    include = '#include "at1_sequence_source.hpp"\n' if names - SOUND_CONTROL else ''
    if names & SOUND_CONTROL:
        include += '#include "at1_sound_control.hpp"\n'
    return include + source, records, retired


def mono_volume_lut(elf):
    elf = require_retail_elf(elf)
    return elf[0x8EF350-0xFF000:0x8F02F0-0xFF000]


def validate_mono(source, elf):
    require_retail_elf(elf)
    for lo, hi, aot in MONO_SPANS:
        if sha(mono_span(source, lo, hi).encode()) != aot:
            raise ValueError(f'native mono audio retail owner drift at {lo:08X}')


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
        expression = r'^L_([A-F0-9]{8})(?=:)'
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
    source = retire_dispatch_entries(source, '0012', retired)
    return '#include "at1_mono_audio.hpp"\n' + source


def first_instruction(word):
    if word >> 16 == 0x27BD:
        return f'set32(c.r[29], c.r[29].w[0] - {65536-(word & 65535)}u);'
    if word == 0x0C0E695C:
        return 'c.budget -= 2;'
    return 'c.r[16].d[0] = ld64((c.r[29].w[0]));'


def snapshot(folder, elf):
    return input_binding(read_inputs(folder), elf)


def input_binding(inputs, elf):
    data = require_retail_elf(Path(elf).read_bytes())
    validate_mono(inputs[MONO_OWNER].decode('utf-8'), data)
    for name, spans in SEQUENCE_SPANS.items():
        authenticate_sequences(inputs[name].decode('utf-8'), spans, data)
    return {'format': 'at1-audio-input-v1', 'elf_sha256': ELF_SHA256, 'files': file_hashes(inputs)}


ADX_PAIRS = {
    'unit_00AF.cpp': (0x3bfeb8, 0x3bff00, 0x3bff68, 'decode_adx_pair', 'finish_adx_pair',
                      ADX_PAIR_ELF_SHA256, ADX_PAIR_AOT_SHA256),
    'unit_00B0.cpp': (0x3c04e8, 0x3c04ec, 0x3c0658, 'decode_adx_stereo_pair', 'decode_adx_stereo_payload',
                      STEREO_PAIR_ELF_SHA256, STEREO_PAIR_AOT_SHA256),
}


def replace_adx_pair(source, spec):
    begin, resume, end, method, continuation, _, generated_sha = spec
    start, tail = f'L_{begin:08X}:\n', f'L_{end:08X}:\n'
    if source.count(start) != 1 or source.count(tail) != 1:
        raise ValueError('ADX decoder labels missing or duplicated')
    head, rest = source.split(start)
    body, suffix = rest.split(tail)
    if sha(body.encode()) != generated_sha:
        raise ValueError('ADX decoder generated source drift')
    return (head + start + f'    ps2::at1_native_music::{method}(c);\n    goto L_{end:08X};\n'
            f'L_{resume:08X}:\n    ps2::at1_native_music::{continuation}(c);\n' + tail + suffix)


def transform(stage, elf, binding=None):
    actual = input_binding(stage.inputs, elf)
    if binding is None:
        binding = actual
    if binding != actual:
        raise ValueError('source/generated binding drift')
    files = dict(stage.inputs)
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
    labels = {pc: f'L_{pc:08X}:\n' for pc in HOOKS}
    sources = {n: b.decode() for n, b in files.items() if re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', n)}
    sites = source_sites(sources, labels.values())
    hooks = {}
    for pc, (word, name) in HOOKS.items():
        label = labels[pc]
        found = sites[label]
        if len(found) != 1:
            raise ValueError('missing/duplicate hook label '+label.strip())
        n, _, offset = found[0]
        text = sources[n]
        if not text.startswith('    ' + first_instruction(word) + '\n', skip_probe(text, offset, pc)):
            raise ValueError('generated first instruction drift '+label.strip())
        text = files[n].decode('utf-8')
        text = text.replace(label, label+f'    ps2::at1_native_music::observe(c, 0x{pc:08X}u);\n', 1)
        if '#include "at1_native_music.hpp"' not in text:
            if not text.startswith('#include "units.hpp"\n'):
                raise ValueError('generated include drift')
            text = '#include "at1_native_music.hpp"\n'+text
        files[n] = text.encode()
        hooks[f'{pc:08X}'] = {'file': n, 'name': name, 'source_instruction': f'{word:08X}'}
    for unit, spec in ADX_PAIRS.items():
        text = replace_adx_pair(files[unit].decode(), spec)
        if '#include "at1_native_music.hpp"' not in text:
            text = '#include "at1_native_music.hpp"\n' + text
        files[unit] = text.encode()
        begin, _, _, method, _, elf_sha, generated_sha = spec
        hooks[f'{begin:08X}'] = {'file': unit, 'name': method,
                                 'source_sha256': elf_sha, 'generated_sha256': generated_sha}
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
    result = {'format': 'at1-audio-native-v9', 'input': binding, 'hooks': hooks,
              'instrumenter_sha256': sha(Path(__file__).read_bytes()),
              'adapter_sources': {name: sha((project/name).read_bytes()) for name in AUDIO_ADAPTERS},
              'files': stage.output_hashes(files, binding['files'])}
    return stage.publish(files, result)


instrument = AotProducer('at1-audio-instrumentation.json', transform, sidecar='input')


def main():
    result = bound_stage_cli(__doc__, snapshot, instrument)
    if result is not None:
        print(json.dumps({'hooks': len(result['hooks']), 'output_files': len(result['files'])}))


if __name__ == '__main__':
    main()
