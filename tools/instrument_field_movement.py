"""Bind the native field movement operation to the retail AOT flight path."""

import re

from instrument_scene_units import block, sha


# A missing native adapter means the complete call graph for the function is
# owned by the new movement operation.
SPANS = {
    'unit_0028.cpp': ((0x1A3B4C, 0x1A4000, 'sweep'),),
    'unit_0029.cpp': (
        (0x1A4000, 0x1A473C, None), (0x1A473C, 0x1A4954, None),
        (0x1A4954, 0x1A4BBC, 'strict_terrain_obstacle'), (0x1A4CAC, 0x1A4D98, 'attempt_step'),
        (0x1A4D98, 0x1A504C, None), (0x1A504C, 0x1A555C, 'classify'),
        (0x1A555C, 0x1A5D00, None), (0x1A5D00, 0x1A5E74, 'edge_displacement'),
        (0x1A64F4, 0x1A6668, 'ramp_join'), (0x1A720C, 0x1A752C, None),
        (0x1A76BC, 0x1A7A7C, None),
    ),
    'unit_002B.cpp': ((0x1AF650, 0x1AF714, None), (0x1AF714, 0x1AF7C0, None)),
    'unit_002C.cpp': (
        (0x1B1238, 0x1B1334, None), (0x1B1334, 0x1B13BC, None), (0x1B13BC, 0x1B1434, None),
        (0x1B1434, 0x1B14DC, 'wall_covered'), (0x1B2600, 0x1B268C, None),
        (0x1B268C, 0x1B26D8, 'overlaps_dynamic_volumes'), (0x1B26D8, 0x1B26F4, None),
    ),
    'unit_002D.cpp': ((0x1B5F1C, 0x1B649C, None), (0x1B649C, 0x1B6840, None)),
    'unit_002F.cpp': (
        (0x1BC278, 0x1BC7C4, None), (0x1BC7C4, 0x1BCA88, None),
        (0x1BCF9C, 0x1BD13C, None), (0x1BD13C, 0x1BD1F8, None),
    ),
}

API = 'ps2::at1_field_movement_source'
RULES_BEGIN = 0xA0BBEC
RULES_END = 0xA0C1D4
RULES_HASH = '1c6dd1b2dabc8c8209048369e4910476eaa1bd19e2bea39a924a15aad904af1c'
SWEEP_CALLS = (0x1A39AC, 0x1BF6DC, 0x1C159C, 0x1C1938)
EMPTY_SHAPE = 21


def original_span(text, lo, hi):
    if hi == 0x1A4000:
        start = text.index(f'L_{lo:08X}:\n')
        return text[start:text.rindex('\n}\n\n}\n') + 1]
    return block(text, lo, hi)


def coverage_rules(image):
    if sha(image.read(RULES_BEGIN, RULES_END - RULES_BEGIN)) != RULES_HASH:
        raise ValueError('field material coverage table drift')
    rules = []
    for shape in range(EMPTY_SHAPE):
        dispatcher = image.u32(RULES_BEGIN + 4 * shape)
        offsets = [word & 0xFFFF for offset in range(0, 32, 4)
                   if (word := image.u32(dispatcher + offset)) >> 16 == 0x25CE]
        if len(offsets) != 1 or offsets[0] < 0x8000:
            raise ValueError(f'field coverage dispatcher drift for shape {shape}')
        table = 0xA00000 + offsets[0]
        if table < RULES_BEGIN or table + 4 * EMPTY_SHAPE > RULES_END:
            raise ValueError('field coverage jump table out of bounds')
        row = []
        for covered_by in range(EMPTY_SHAPE):
            leaf = image.u32(table + 4 * covered_by)
            if leaf == 0x1A7520:
                # This entry branches into the common return after assigning 21.
                value = EMPTY_SHAPE
            elif leaf == 0x1A7524:
                # This entry keeps the first argument.
                value = shape
            else:
                word = image.u32(leaf + 4)
                if image.u32(leaf) != 0x03E00008 or word >> 16 != 0x2402:
                    raise ValueError(f'field coverage result drift for {shape}/{covered_by}')
                value = word & 0xFFFF
            if value > EMPTY_SHAPE:
                raise ValueError('field coverage shape out of range')
            row.append(value)
        rules.append(tuple(row))
    return tuple(rules)


def validate(files, image):
    for unit, spans in SPANS.items():
        text = files[unit].decode()
        for lo, hi, _ in spans:
            source, instructions = DIGESTS[lo]
            if sha(original_span(text, lo, hi).encode()) != source or sha(image.read(lo, hi-lo)) != instructions:
                raise ValueError(f'native field movement source drift at {lo:08X}')
    for caller in SWEEP_CALLS:
        if image.u32(caller) != 0x0C068ED3:
            raise ValueError(f'field movement caller drift at {caller:08X}')
    if image.u32(0x1A7520) != 0x24020015 or image.u32(0x1A7524) != 0x03E00008:
        raise ValueError('field coverage end bindings drift')
    return coverage_rules(image)


def native_rules_source(rules):
    rows = ''.join('        {{' + ', '.join(map(str, row)) + '}},\n' for row in rules)
    return (f'namespace {API} {{\n'
            'const motion::ClipRules& clip_rules() {\n'
            '    static constexpr motion::ClipRules rules{{\n' + rows +
            '    }};\n    return rules;\n}\n}\n')


def instrument_unit(text, unit, rules):
    spans = [(lo, hi, native, original_span(text, lo, hi)) for lo, hi, native in SPANS[unit]]
    remainder = text
    for _, _, _, source in spans:
        remainder = remainder.replace(source, '', 1)
    for lo, _, native, source in spans:
        replacement = f'L_{lo:08X}:\n    {API}::{native}(c);\n    return;\n' if native else ''
        retired = [label for label in re.findall(r'^L_[0-9A-F]{8}:', source, re.M)
                   if f'goto {label[:-1]};' in remainder and (not native or label != f'L_{lo:08X}:')]
        if retired:
            replacement += '\n'.join(retired) + '\n    throw std::runtime_error("Retired field movement continuation");\n'
        text = text.replace(source, replacement, 1)
    if unit == 'unit_0028.cpp':
        text = native_rules_source(rules) + text
    return '#include "at1_field_movement_source.hpp"\n#include <stdexcept>\n' + text


DIGESTS = {
    0x1A3B4C: ('0f0c9fb1694628f586adae0daed0349029c45fd32ebe18cd5757e49264d5b444',
               'd9d3ff3d444250e8c6e24182668b40ec0e20a2d530d2637fc19f7a37744b24b0'),
    0x1A4000: ('fb1338b3c8865dcbd2a0e306b02dbf858e62886cba84a00aef68f8fc4908cb1c',
               '1f6ededeb3a6ce79f32dc5d408cf130e009f28326c45622605ee742f5630983a'),
    0x1A473C: ('4868210f37439aea46abc32909c1115360460be0903202c688ff0499676b1eeb',
               'c34dcc80c5fad5ee8af844ee5ec3062bc3e162ecc48ccc27571d61f110271634'),
    0x1A4954: ('ea2ecd96ce1030273607f38eca6b8856777f4db721ed53c1b81b8f0fb7a288f7',
               'd4b826b367d5979890922f41e5a946406b57c06e22ab93162ef832c1c576929c'),
    0x1A4CAC: ('965ae01dc239973c1dc033b4fdb8f494b4a8e363cc8056d3f75a159fb95cb1f0',
               '27da144f01665beda616cb6effa2356e7e68284dc5a442374673f86d0120fb23'),
    0x1A4D98: ('5a7c21c1a63345de4d0b29712570dfbdadc3e010886a7ffb0e0424ee4f9559a9',
               '6cbd7203a06e753ddc2beb757bddb6e568f87dd70f11087d48aea9bf24ee4e49'),
    0x1A504C: ('bf5fea93fc5fdaa4d35f956c3af53fe352257082f70a603a1d7ec655b865f8f5',
               '24fcd5bf7c8f2a053feb8545b1c0c38b01c1bedd1c7ef9f13f4c56e692664648'),
    0x1A555C: ('e7de20140e10ea1ef69e5688d5d7c34b80e1da3c920f12083090a85fa0c23e5a',
               '2a5c4b87bf3a6fbc7fa907ab1a997dec4c41660f5b271b781b8aac078a53d94f'),
    0x1A5D00: ('81a8e8b67f524fe97df21433ffa8f763553938b0aa6be7e0962c243aa9dc40d3',
               'dacb1cc3ce9bf649b37e302f2aecde69c4376d262da3ce3cc631e5f0aeb3f369'),
    0x1A64F4: ('891ae6480b972ee244fc7164aef622da9e94813dd68c20cae94565bb70d776bb',
               'c93c522e19e6fd84bbaa7adc1c1716a77f645a0f2dc55c1037ac5338b29c8025'),
    0x1A720C: ('f6c8031f1d1ebba7e36b06471134622abfc093bffecf6056e2ab0ea884f6d49a',
               'a78f0fcf0c439e0a153270a29681eb38147c338cc553468783a80ff44ce0f29f'),
    0x1A76BC: ('6ab43078629eb99fbe0ea3c5c3015618aa24101fac344230d2428a0bd944fa6d',
               '11abb49f082dce83af65b78d6d2bc7e51fe4fc4568bc8b7a2bb131db950ebb83'),
    0x1AF650: ('82c76c896ea1512a53d5ff3d20485e91071b7e6142c3e59d46ee56db4f8ec1de',
               'd22b5e24d858678fcbbdd18324d0d8418e54f940c63036bd51783f7be0383cd5'),
    0x1AF714: ('22e8a3a283d7dc9209c1400a2d2b8fb4d02327f0b979cd1edf48e36484677f75',
               '1c0f74de5d1a7ec5bb09d4b0899c97e56d8adf4c1cc176c2ecd1fa19c834cf7c'),
    0x1B1238: ('72bec1a4a4b34d021074578be174fe1048bbb3c489d07fa661b6036d790ef18a',
               '1600291172f671fc6aeaddbcd88ed444df4ada3d4020be3af18ae3e7f9afaf8b'),
    0x1B1334: ('665628264b7d09633e66207b4a9a4936365437256ae9796cea999c52cad8a4d7',
               'd8fd037c968b56df2b67d1288d7e477aa34544e8e178ed8e3eb2e3a1de22701e'),
    0x1B13BC: ('be186071899fcf01431373a7f8fff97f92a7d60c9ab0f5c00b1c55f58a365f72',
               'ce9ff6c7e67cd8f88885add2d234ef115548ab7b569258396bf10cdebb00d006'),
    0x1B1434: ('8ea9880e0f980f15be286bdc69f19c8a4323d11ee209ac361c648a0e7273088a',
               '1d110275d30234a9f1fc07bc0a00c8a9b9a04b397dc0df04b707aafc5ee060e4'),
    0x1B2600: ('bc53aa2dfb784816d4ea0546f14590a7c6de7bf170a77936dbea594c800d61a5',
               'e4b431960905006e6e1667d16504b70a6e89aa46db8ebc20286f6930fcea0564'),
    0x1B268C: ('c1cae19dfd8289cfdc14c8e05550a112b16e4d0b34d378abb5d9c8aa67cb3c03',
               '3c36e70ed56f6872fbf487312fea68cc3860ff49c9cb6524fde1ca1f6ae41335'),
    0x1B26D8: ('d0abded182f802e1492b215f0aa118b73838342ae1f2a22ee338ff318a9c33b1',
               'e72da3f96d36f01724917d3f05527884c14bd3ce56d914f76c7c7109ca3b0348'),
    0x1B5F1C: ('3ca0b63b9bb43bbad11568469f427b3520ee763c830e02a007b8473f0efc9e60',
               '48f186ec41730a75b3eda1999ab1274ff1dd2da67bbaaa315a9cd95c8e7b69f0'),
    0x1B649C: ('891848c2f220e415af8c3be6855d425181c430c6e87801643b4250ef659bc4d3',
               'be1126f3af169830037517499526af1dce50ebe33b6aa15f92a335e23882c34e'),
    0x1BC278: ('9a5de84ca71d3b3a6c933014e1ed4db26b9fa757bae7582ba82c934198dedf1f',
               'bf74ab55ff52acbd46204b0de032a7afa8bc65a7ec039d4f4ec97ee2ed8efb5b'),
    0x1BC7C4: ('dc18fbb6ea40084074991e8d8452ca7c8896edd36c2f6ccb103241f9da0e8e62',
               '17cd403a4a3737a15b2d99d4b996c7b068c89fb245af7efcc211ca485f05b905'),
    0x1BCF9C: ('2f2094b787b89e2b53b2a0983a0131d3a57b521300635a4c22560cc2cfe41735',
               'bb0f14c2439caf9383ae5d06041c0fbedd6efd303b0da563c4983d310f61a67a'),
    0x1BD13C: ('ed4952c8914940c60e4a667e616768634e072cbf77df35eb0a0f0e1f109a707a',
               'b36d05f315adf5ce3c1b5b28cc4232c460ebfe0ce292fb7bd20bd4bcad48857a'),
}
