#!/usr/bin/env python3
"""Add UI begin/end/threshold guards AFTER the existing text-ascii stage.

The parent must call at1_ui_text::observe first inside at1_text::observe for the
already instrumented shared 1321D4/132CD8 metric labels. Do not double-inject them.
Input is read-only; output must be a fresh, disjoint, owned directory.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
from compile_native_text_overlay import BINDING, load_json, exact_keys
from instrument_text_units import inventory
from game_source_bindings import UI_PROFILE_PATH, inspect_system_menu, load_profile

PROFILE = load_profile()
if PROFILE.elf_sha256 != BINDING['elf_sha256'] or PROFILE.serial != BINDING['serial']:
    raise ValueError('UI profile and text package source disagree')
HOOKS = PROFILE.group('ui')
# Prompt leaf is a real native sprite consumer, not an ordinary glyph hook.
PROMPT_HOOKS = PROFILE.group('prompt')
# Already injected by the text stage, delegated core -> UI BEFORE the native
# pointer store. Do not add a second UI call or another generated-unit change.
DELEGATED_COPIES = PROFILE.group('copy')
DELEGATED_METRICS = PROFILE.group('metric')

# Recipe's one-slot announcement, not the shared variadic formatter. Pin the
# complete producer before adding operand capture and its matching retirement.
RECIPE_MESSAGE_AOT_SHA = 'bf42386425602b97ed3c8de3788263bcb010e64f0ce38189a33c4aa1143b07e8'
RECIPE_MESSAGE_WORDS = {0x3144f4: 0x0c0b5df3, 0x314514: 0x0c0f5a46, 0x314518: 0x24a5fa50,
                        0x31453c: 0x0c04fcf0, 0x314544: 0x3404e9a0,
                        0x13f3c0: 0x27bdfff0, 0x13f3d0: 0x0c04fb62,
                        0x315054: 0x0c0f5a46, 0x315058: 0x27a80020,
                        0x315114: 0x0c0f5a46, 0x315118: 0x27a90020,
                        0x317120: 0x0c0f5a46, 0x317124: 0x27a80020,
                        0x3171e0: 0x0c0f5a46, 0x3171e4: 0x27a90020,
                        0x315120: 0x0c04f30e, 0x3171ec: 0x0c04f30e,
                        0x315b74: 0x0c04fcf0, 0x13cc9c: 0x01e0f809,
                        0x315810: 0x0c0f5a46, 0x315814: 0x24a5fbd8,
                        0x31581c: 0xae306b64, 0x31582c: 0x0c04fd38,
                        0x13f4a4: 0x0c04fb62, 0x13f4f0: 0x0c04fd11,
                        0x3145e4: 0x0c0f5a46, 0x3145e8: 0x24a5fa78, 0x3145f0: 0xadf07e78,
                        0x3167f4: 0x0c0f5a46, 0x3167f8: 0x24a5fa78, 0x316800: 0xadf07e78,
                        0x314a60: 0x0c04794c, 0x316a98: 0x0c04794c,
                        0x116560: 0xae320000, 0x117638: 0x0c04c8cf, 0x312d94: 0x0c0478f5}
RECIPE_COPY_PRODUCERS = (
    (0x314e40, 0x3152f4, 'ad06c829292b61e95850312e0e800545a27cc5b2e627af71b49427c3b5f6518e',
     ((0x315054, 8), (0x315114, 9)), (0x315128,)),
    (0x316f0c, 0x3172bc, 'dfa4b5a7cfec1ea2965a82fd0bd0b3d4a3e692e8a66d0b87f1c89fe38046d55e',
     ((0x317120, 8), (0x3171e0, 9)), (0x3171f4,)),
    (0x3155d4, 0x315874, '9ffce0b6e5af0da6788d2e090a8a976008cd8eaf03b26f21d701661026004aa5',
     ((0x315810, '- 1064u'),), (0x315834,)),
    (0x314584, 0x3148dc, '29453ab99a8bef1b227f9d3ee422df98d441780215c40e70ec9c39c0da5e6ebe',
     ((0x3145e4, '- 1416u'),), (0x3145ec,)),
    (0x316794, 0x316970, 'aa0a3d80014354ee1cd77e6016377a3b8f9dc36f8e5a86463f500aabe008860a',
     ((0x3167f4, '- 1416u'),), (0x3167fc,)),
    (0x314a58, 0x314a70, '933d78cd8aeae14d564b148d89c00443a6a010056cda3c81c3a423fc484c3878', (), (0x314a58,)),
    (0x316a90, 0x316aa0, 'af129af66ab36c1a4a75bed9b437ae7548f63a73a58d930339c1e6f312d0c5a0', (), (0x316a90,)),
)


def recipe_pinned_body(source, lo, hi, digest, predecessor=('', '')):
    begin, end = f'L_{lo:08X}:\n', f'L_{hi:08X}:\n'
    if source.count(begin) != 1 or source.count(end) != 1:
        raise ValueError(f'Recipe missing/duplicate body {lo:08X}')
    body = source[source.index(begin):source.index(end)]
    # Restore only the exact authenticated predecessor insertion at its
    # original label; never strip arbitrary observers or compile this copy.
    before, after = predecessor
    original = body.replace(after, before, 1) if after and body.count(after) == 1 else body
    if sha(original.encode()) != digest:
        raise ValueError(f'Recipe complete AOT body drift {lo:08X}')
    return body


def validate_recipe_consumers(sources):
    modal = 'L_0013CC38:\n'
    menu_keyboard = ('    ps2::at1_desktop_pointer::session().menu_keyboard_observe(c, 0x0013CC38u, '
                     'std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n')
    for unit, lo, hi, digest in (
        ('000F', 0x13cc18, 0x13cd68, '80f3fc95cf882e331a7fa8f82f7dc66465acbfe1bfbea18f139654f2deba34ee'),
        ('000F', 0x13f444, 0x13f4c0, 'af62ee628261c30610c3ee803577e8a44b4ac41888f7c4d0da3f16afdd775cc1'),
        ('000F', 0x13f4e0, 0x13f504, '00c5ae96f8255a31e3bb48de466ac1212323313735475cd62695ebddee72b752'),
        ('000F', 0x13f2c8, 0x13f330, '5beba62aeea8cd6a9bbc44adeea512b6476b4447baceda2061b552fad4c61da1'),
        ('0005', 0x116510, 0x116588, '50cae4b979748470564bfd04b4859b794572f49cd7b982468a8ef31e07a4035e'),
        ('0005', 0x11724c, 0x117358, '05b481e9971809379dbe905e58758c1e0801a4d2feaae0a22f929346bda78e2b'),
        ('0005', 0x117638, 0x117648, 'a09846d8eb0da547c4c758feb1794d28527db0b33ace224fde34c59727475ae4'),
    ):
        overlap = (modal, modal+menu_keyboard) if lo == 0x13cc18 else ('', '')
        recipe_pinned_body(sources[f'unit_{unit}.cpp'], lo, hi, digest, overlap)


CRAFTING_HEADING_UNIT = 'unit_0087.cpp'
# Each panel uses the retail formatter, writes its own type-16 widget, and
# draws that same list. Pin the three source/return spans and shared draw walk.
CRAFTING_HEADINGS = (
    (0x31eb98, 0x31ed00, 'eb7f4229eaf60292b8ed30552270be6e6496b9b15e523369364b8fcf4398ef1f',
     0x31ebb0, 280, 0x31ecf8),
    (0x31f45c, 0x31f704, 'fb8e027a3f451af172551c966d76cf1e8c95d67ac6ae3e0e448a5d3d239b8c6d',
     0x31f474, 264, 0x31f6fc),
    (0x31fdb8, 0x31fe00, '419056414086315cd973b08055e7180d3bc914cf9d1def502fb02c0ccd4d384a',
     0x31fdd0, 232, 0x31fdf4),
)


def instrument_crafting_headings(sources, image):
    recipe_pinned_body(sources['unit_0005.cpp'], 0x1163b0, 0x116420,
                       '1ac40f29ea7014bccf61bab16cff81da9f7d0407ff0a64e00a8daeca34227b4e')
    recipe_pinned_body(sources['unit_0006.cpp'], 0x119060, 0x119088,
                       '8a0d6f29aa11d9ae21beda1e848f0cdb395a8cc5be48fbc42883ca5512ab8394')
    source = sources[CRAFTING_HEADING_UNIT]
    for lo, hi, digest, capture, amount, retire in CRAFTING_HEADINGS:
        for pc, word in ((capture, 0x0c0f5a46), (capture + 4, 0x24a50000 | (0x10000 - amount)),
                         (capture + 12, 0xae110078), (retire - 8, 0x0c046418)):
            if struct.unpack('<I', image.read(pc, 4))[0] != word:
                raise ValueError(f'Crafting heading ELF drift {pc:08X}')
        stock = recipe_pinned_body(source, lo, hi, digest)
        call = (f'c.r[31].sd[0] = static_cast<std::int32_t>(0x{capture+8:08X}u); '
                f'set32(c.r[5], c.r[5].w[0] - {amount}u);  if (depth < kMaxDepth) unit_00B5(c, 225u')
        label = f'L_{retire:08X}:\n'
        if stock.count(call) != 1 or stock.count(label) != 1:
            raise ValueError(f'Crafting heading capture/draw return drift {capture:08X}')
        capture_hook = f' ps2::at1_ui_text::observe(c, 0x{capture:08X}u);  if'
        updated = stock.replace(call, call.replace('  if', capture_hook, 1), 1)
        updated = updated.replace(label, label + f'    ps2::at1_ui_text::observe(c, 0x{retire:08X}u);\n', 1)
        source = source.replace(stock, updated, 1)
    return '#include "at1_ui_text.hpp"\n' + source


def instrument_recipe_message(source, image):
    for pc, expected in RECIPE_MESSAGE_WORDS.items():
        if struct.unpack('<I', image.read(pc, 4))[0] != expected:
            raise ValueError(f'Recipe message ELF instruction drift {pc:08X}')
    begin, end = 'L_0031442C:\n', 'L_00314584:\n'
    if source.count(begin) != 1 or source.count(end) != 1:
        raise ValueError('Recipe message AOT owner is missing or duplicated')
    a, b = source.index(begin), source.index(end)
    body = source[a:b]
    if sha(body.encode()) != RECIPE_MESSAGE_AOT_SHA:
        raise ValueError('Recipe message complete producer drift')
    # After the original JAL delay slot: a0=destination, a1=source template,
    # a2=stock resolved item name, ra=31451c. Preserve the original call,
    # depth guard, registers and return path (including preemption/unwind).
    seam = 'set32(c.r[5], c.r[5].w[0] - 1456u);  if (depth < kMaxDepth) unit_00B5(c, 225u'
    resume = 'L_00314544:\n'
    if body.count(seam) != 1 or body.count(resume) != 1:
        raise ValueError('Recipe message call/return seam drift')
    body = body.replace(seam, seam.replace('  if', ' ps2::at1_ui_text::observe(c, 0x00314514u);  if', 1), 1)
    body = body.replace(resume, resume + '    ps2::at1_ui_text::observe(c, 0x00314544u);\n', 1)
    recipe_pinned_body(source, 0x315b3c, 0x315bc0, '86f4bd1f3e68d8c9eb892eaf1f04c45bd27ca95d8992c5b37cfb677cae3640b3')
    source = source[:a] + body + source[b:]
    for lo, hi, digest, captures, retires in RECIPE_COPY_PRODUCERS:
        original = updated = recipe_pinned_body(source, lo, hi, digest)
        for pc, operand in captures:
            delay = (f'set32(c.r[{operand}], c.r[29].w[0] + 32u);' if isinstance(operand, int) else
                     f'set32(c.r[5], c.r[5].w[0] {operand});')
            edge = (f'c.r[31].sd[0] = static_cast<std::int32_t>(0x{pc+8:08X}u); {delay}'
                    '  if (depth < kMaxDepth) unit_00B5(c, 225u')
            if updated.count(edge) != 1:
                raise ValueError(f'Recipe formatter call/slot drift {pc:08X}')
            updated = updated.replace(edge, edge.replace('  if', f' ps2::at1_ui_text::observe(c, 0x{pc:08X}u);  if', 1), 1)
        for pc in retires:
            label = f'L_{pc:08X}:\n'
            if updated.count(label) != 1:
                raise ValueError(f'Recipe missing retirement edge {pc:08X}')
            updated = updated.replace(label, label + f'    ps2::at1_ui_text::observe(c, 0x{pc:08X}u);\n', 1)
        source = source.replace(original, updated, 1)
    return '#include "at1_ui_text.hpp"\n' + source


# Exact retail field pickup: operands after the formatter delay slots, before
# any clobber, and the real stock-copy and popup continuations.
PICKUP_WORDS = {
    0x19be8c:0x27bdfdc0, 0x19bed8:0x0c0b64b3, 0x19bf6c:0x0c04c9fd,
    0x19bf84:0x0c0f5a46, 0x19bf88:0x0200382d, 0x19bf9c:0x0c0f5a46, 0x19bfa0:0x27a60100,
    0x19bfac:0x0c0f5bd4, 0x19bfb0:0x03a0282d, 0x19bfd4:0x27bdffe0,
    0x19c010:0x0c04fcf0, 0x19c014:0x240a0001,
    0x2d92cc:0x27bdffd0, 0x2d94a8:0x0c0f5a46, 0x2d94ac:0,
    0x13f3d0:0x0c04fb62, 0x13f2e0:0x0c0f5bd4, 0x13f2e8:0xae300040,
}
PICKUP_PINS = (
    ('0026',0x19be8c,0x19bfd4,'1cf62d69993e4b8ee0b454f124dace068b2696ce719c6d061f21bc28813d13fb'),
    ('0026',0x19bfd4,None,'e9d7027ee27a0f021626122d047708a3b8968f20fa333141f53fbeeca73e7527'),
    ('0027',0x19c000,0x19c0b0,'6f1f17c5821d3fb7fa53361912548b81d3c259ded13eda14a0d75f78c8869d56'),
    ('0076',0x2d92cc,0x2d94cc,'f5bcfe71f2e1906bd860e2cb0e0f208750e3ccdcdd8818a4b57ea8237c38a7b7'),
    ('000F',0x13f3c0,0x13f3e4,'300a74c83531f55393e4db3efd2007c002ca3ae0fc36c4e94f06d9f17ca7d2ec'),
    ('000F',0x13ed88,0x13edf8,'78f43052c1b2bca6dff027d2696ab3ec64d7de27d3511d035a937a74ebb27566'),
    ('000F',0x13f2c8,0x13f330,'5beba62aeea8cd6a9bbc44adeea512b6476b4447baceda2061b552fad4c61da1'),
    ('002F',0x1be8ec,0x1be9e8,'f4c720f1bf29321c08df522cf0deba16cf5c3a21d76dcca79f583ba875746e76'),
    ('002F',0x1bebf8,0x1bec10,'c38d4603428f2b7b88771796d11e9e6d6f1aced1cb7254c993a0e696f4d6b234'),
    ('002F',0x1bed84,0x1bed8c,'e2fd27e83a06ab965b09dad87231b0bb2f4b7e8768f7fed7e5ec77860496c029'),
    ('0030',0x1c08d4,0x1c08ec,'3b2b5ade706e79c642e406e25610e59bac5abcfe64e82b539bf93a73e65f417e'),
    ('0030',0x1c0908,0x1c0910,'e46a03a43ce342dadcf31b6f3f014427300a71cec03b8f2b094d3cb38ad9ef83'),
    ('0032',0x1c8f3c,0x1c8f88,'20b6e9975be5a89b245fa087a9ebdca715f0219531f28c1aaa67e02d9273e0b7'),
    ('0032',0x1c9050,0x1c909c,'cbf9f96d56fcb728a91c1dd03a14d0f223e430e37ef8416d342bdfb73e128869'),
)


def pickup_body(source, lo, hi):
    start = f'L_{lo:08X}:\n'
    stop = f'L_{hi:08X}:\n' if hi is not None else '\n}\n\n}'
    if source.count(start) != 1 or source.count(stop) != 1:
        raise ValueError(f'Field pickup AOT boundary {lo:08X}')
    return source[source.index(start):source.index(stop, source.index(start))]


def instrument_field_pickup(sources, image):
    for pc, expected in PICKUP_WORDS.items():
        if struct.unpack('<I', image.read(pc, 4))[0] != expected:
            raise ValueError(f'Field pickup ELF instruction drift {pc:08X}')
    for unit, lo, hi, digest in PICKUP_PINS:
        if sha(pickup_body(sources[f'unit_{unit}.cpp'], lo, hi).encode()) != digest:
            raise ValueError(f'Field pickup complete AOT body drift {lo:08X}')
    result = {}
    for unit, captures, labels in (
        ('0026', ((0x19bf84, 'c.r[7].d[0] = c.r[16].d[0] + 0ull;'),
                  (0x19bf9c, 'set32(c.r[6], c.r[29].w[0] + 256u);')), (0x19be8c,0x19bfb4)),
        ('0027', ((0x19c010, 'set32(c.r[10], 0u + 1u);'),), (0x19c018,)),
        ('0076', ((0x2d94a8, ''),), ()),
    ):
        name = f'unit_{unit}.cpp'
        text = sources[name]
        for pc, delay in captures:
            saved = f'c.r[31].sd[0] = static_cast<std::int32_t>(0x{pc+8:08X}u);'
            line = saved + (' '+delay if delay else '') + '  if (depth < kMaxDepth)'
            if text.count(line) != 1:
                raise ValueError(f'Field pickup formatter delay seam {pc:08X}')
            hook = f' ps2::at1_ui_text::observe(c, 0x{pc:08X}u);'
            text = text.replace(line,line.replace('  if',hook+'  if',1),1)
        for pc in labels:
            label = f'L_{pc:08X}:\n'
            if text.count(label) != 1:
                raise ValueError(f'Field pickup lifecycle seam {pc:08X}')
            text = text.replace(label,label+f'    ps2::at1_ui_text::observe(c, 0x{pc:08X}u);\n',1)
        result[name] = ('#include "at1_ui_text.hpp"\n'+text).encode()
    return result


# This is the final line-array reduction inside the original measurement owner.
# Earlier controls, proportional metrics and wrap hooks still execute unchanged.
LAYOUT_AOT_SHA = '7c79c621702b7ccef4d3dadbed1126bccdc5408d5c9f99276e3cc7bd59c6490e'
LAYOUT_CALL = '    if (ps2::at1_text_layout::reduce(c)) goto L_00132E24;\n'
LAYOUT_TAIL = ('    c.r[15].d[0] = ld8((c.r[29].w[0] + 28u));\n'
               '    set32(c.r[15], c.r[15].w[0] + 1u);\n'
               '    st16((c.r[16].w[0] + 48u), static_cast<std::uint16_t>(c.r[15].w[0]));\n'
               '    st8((c.r[28].w[0] - 31408u), static_cast<std::uint8_t>(0u));\n'
               '    c.budget -= 4;\n')


def instrument_text_layout(source):
    begin, end = 'L_00132D70:\n', 'L_00132E34:\n'
    if (source.count(begin) != 1 or source.count(end) != 1 or
            'at1_text_layout' in source or 'L_00132E24:' in source):
        raise ValueError('missing/duplicate native text layout boundary')
    body = source[source.index(begin):source.index(end)]
    if sha(body.encode()) != LAYOUT_AOT_SHA or not body.endswith(LAYOUT_TAIL):
        raise ValueError('native text layout complete AOT body drift')
    replacement = body.replace(begin, begin + LAYOUT_CALL, 1)
    replacement = replacement[:-len(LAYOUT_TAIL)] + 'L_00132E24:\n' + LAYOUT_TAIL
    return '#include "at1_text_layout.hpp"\n' + source.replace(body, replacement, 1)


def inverse_text_layout(source):
    # Exact inverse for compatibility tests, not an admission bypass.
    return (source.replace('#include "at1_text_layout.hpp"\n', '', 1)
            .replace(LAYOUT_CALL, '', 1).replace('L_00132E24:\n', '', 1))


ATTACK_CAPTION_UNIT = 'unit_006E.cpp'
ATTACK_CAPTION_BODIES = (
    (0x2b9850, 0x2b9948, 'aa15c66860282996b33d0fbcf3d4bf0b5a8892eedacd68786ecd6b27790e7841'),
    (0x2b9980, 0x2b99f8, '99901ea541808c0672faee50a158fe11cbdf89aa503216dcc04b1532efb7d45c'),
)
ATTACK_CAPTION_EDGE = ('    set32(c.r[16], c.r[16].w[0] + 54u);\n'
                       '    set32(c.r[19], static_cast<std::uint32_t>(static_cast<std::int32_t>(c.r[16].w[0]) >> 1));\n')
ATTACK_CAPTION_HOOK = '    ps2::at1_ui_text::size_attack_caption(c);\n'


def instrument_attack_caption(source, image):
    for pc, word in ((0x2b9888, 0x26100036), (0x2b988c, 0x00109843),
                     (0x2b9928, 0x0c0ae614), (0x2b99dc, 0x0c0478f5)):
        if image.u32(pc) != word:
            raise ValueError(f'attack caption ELF instruction drift {pc:08X}')
    producer, _ = (recipe_pinned_body(source, begin, end, digest)
                   for begin, end, digest in ATTACK_CAPTION_BODIES)
    if producer.count(ATTACK_CAPTION_EDGE) != 1 or ATTACK_CAPTION_HOOK in source:
        raise ValueError('attack caption width seam drift or duplicate')
    prefix, tail = ATTACK_CAPTION_EDGE.split('\n', 1)
    output = source.replace(producer, producer.replace(ATTACK_CAPTION_EDGE,
                            prefix + '\n' + ATTACK_CAPTION_HOOK + tail, 1), 1)
    include = '#include "at1_ui_text.hpp"\n'
    return output if include in output else include + output


def active_profile(profile=None):
    if profile is None:
        profile = load_profile()
        if profile.elf_sha256 != BINDING['elf_sha256'] or profile.serial != BINDING['serial']:
            raise ValueError('UI profile and text package source disagree')
    required = {
        'ui': {'ui.draw.begin', 'ui.draw.end', 'ui.measure.begin',
               'ui.measure.threshold', 'ui.measure.end'},
        'prompt': {'ui.prompt.sprite'}, 'copy': {'ui.text.copy'},
        'metric': {'ui.draw.advance', 'ui.measure.advance'},
    }
    if any({hook.name for hook in profile.hooks if hook.group == group} != names
           for group, names in required.items()):
        raise ValueError('UI profile does not match the native observer contract')
    return profile


def sha(data):
    return hashlib.sha256(data).hexdigest()


def system_widget_binding(profile, image):
    """Recover layout operands from the exact original pure preparation body.

    Indices are instruction positions in the source-bound function, not guest
    addresses or independent layout constants. Its complete hash pins the
    control flow and arithmetic, while form checks make extraction fail closed.
    """
    evidence = profile.menu_evidence
    proof = evidence['system_menu']['native_widget_prepare']
    spans = {s['name']: s for s in evidence['source_spans']}
    span = spans['system_widget_values']
    begin, end = int(span['begin'], 16), int(span['end'], 16)
    raw = image.read(begin, end - begin)
    if sha(raw) != proof['source_sha256'] or len(raw) != 119 * 4:
        raise ValueError('System widget preparation source body drift')
    words = struct.unpack('<119I', raw)

    def immediate(index, opcode, rs, rt, signed=False):
        word = words[index]
        if (word >> 26, word >> 21 & 31, word >> 16 & 31) != (opcode, rs, rt):
            raise ValueError('System widget preparation instruction form drift')
        result = word & 0xffff
        return result - 0x10000 if signed and result & 0x8000 else result

    def address(high, low, target):
        return (immediate(high, 15, 0, 15) << 16) + immediate(low, 9, 15, target, True)

    info = inspect_system_menu(image, evidence)
    if info['rows'] != 6 or info['widget_template']['stride'] != 48:
        raise ValueError('System native preparation requires recovered six-row layout')
    gp = int(proof['global_pointer'], 16)
    selection_table, arrow_table = address(4, 5, 3), address(7, 8, 5)
    selections = list(struct.unpack('<6I', image.read(selection_table, 24)))
    arrows = list(struct.unpack('<6I', image.read(arrow_table, 24)))
    choice_tables = [gp + immediate(i, 9, 28, 14, True) for i in (51, 57, 63)]
    choices = [list(struct.unpack('<2I', image.read(table, 8))) for table in choice_tables]
    draw = spans['system_draw']
    draw_begin, draw_end = int(draw['begin'], 16), int(draw['end'], 16)
    call_sites = [pc for pc in range(draw_begin, draw_end, 4)
                  if image.u32(pc) >> 26 == 3 and
                  ((pc + 4) & 0xf0000000 | (image.u32(pc) & 0x03ffffff) << 2) == begin]
    if len(call_sites) != 1 or image.u32(draw_begin) >> 16 != 0x27bd:
        raise ValueError('System native preparation caller/frame drift')
    stack_word = image.u32(draw_begin) & 0xffff
    if not stack_word & 0x8000:
        raise ValueError('System draw frame is not a stack allocation')
    layout = {
        'selection': selections, 'arrows': arrows,
        'choices': [immediate(i, 43, 11, 15) for i in (54, 60, 66)],
        'meters': [
            [immediate(69, 32, 8, 15), immediate(68, 43, 11, 15), immediate(67, 9, 0, 15),
             immediate(77, 43, 11, 15), immediate(85, 37, 11, 15),
             immediate(88, 41, 11, 15), immediate(90, 43, 11, 15)],
            [immediate(93, 32, 8, 15), immediate(92, 43, 11, 15), immediate(91, 9, 0, 15),
             immediate(100, 43, 11, 15), immediate(108, 37, 11, 15),
             immediate(111, 41, 11, 15), immediate(113, 43, 11, 15)],
        ],
        'modes': [immediate(i, 41, 11, 15) for i in (115, 118)],
        'stride': immediate(6, 9, 0, 9), 'visibility_offset': immediate(20, 41, 15, 0),
        'extent': immediate(70, 9, 0, 12), 'divisor': immediate(72, 9, 0, 13),
        'knob_bias': immediate(87, 9, 15, 15, True),
    }
    # Shared operands are an API contract of the native implementation.
    if (layout['stride'] != immediate(10, 9, 0, 10) or
        layout['divisor'] != 100 or layout['extent'] != 250 or
        layout['knob_bias'] != immediate(110, 9, 15, 15, True) or
        [m[0] for m in layout['meters']] != [4, 3] or
        [immediate(i, 36, 8, 15) for i in (49, 55, 61)] != [0, 1, 2] or
        any(immediate(i, 32, 8, 15) != 5 for i in (114, 116))):
        raise ValueError('System native preparation semantic operands drift')
    widget_bytes = info['widget_template']['records_before_terminator'] * layout['stride']
    writes = [(i * layout['stride'] + layout['visibility_offset'], 2)
              for i in selections + arrows + [i + 1 for i in arrows]]
    writes += [(offset, 4) for offset in layout['choices']]
    writes += [(m[i], 4 if i in (1, 3, 6) else 2) for m in layout['meters'] for i in (1, 3, 4, 5, 6)]
    writes += [(offset, 2) for offset in layout['modes']]
    if any(offset < 0 or offset + size > widget_bytes or offset % size for offset, size in writes):
        raise ValueError('System native preparation field exceeds original widget storage')
    return {
        'entry': begin, 'continuation': call_sites[0] + 8, 'global_pointer': gp,
        'owner_bytes': info['owner_stack_bytes'], 'caller_stack_bytes': 0x10000 - stack_word,
        'selected_offset': immediate(13, 33, 4, 15),
        'widgets': int(info['widget_template']['address'], 16), 'widget_bytes': widget_bytes,
        'settings': address(1, 2, 8), 'selection_table': selection_table,
        'arrow_table': arrow_table, 'instruction_budget': proof['instruction_budget'],
        'choice_tables': choice_tables, 'choice_sources': choices, 'layout': layout,
    }


def system_widget_prefix(binding):
    def number(value):
        return f'{value}u' if value >= 0 else str(value)

    def array(values):
        return '{{' + ', '.join(array(v) if isinstance(v, list) else number(v) for v in values) + '}}'

    lines = ['#include "at1_system_menu.hpp"', 'namespace {',
             'constexpr ps2::at1_system_menu::Binding at1_system_menu_binding{']
    for name, value in binding.items():
        if name == 'layout':
            lines.append('    .layout = {')
            for field, item in value.items():
                if field == 'meters':
                    rendered = '{{' + ', '.join('{' + ', '.join(map(number, row)) + '}' for row in item) + '}}'
                else:
                    rendered = array(item) if isinstance(item, list) else number(item)
                lines.append(f'        .{field} = {rendered},')
            lines.append('    },')
        else:
            lines.append(f'    .{name} = {array(value) if isinstance(value, list) else number(value)},')
    return '\n'.join(lines + ['};', '}', ''])



MENU_DRAW = '''    { const int native = ps2::at1_ui_text::draw_menu_label(c, at1_main_labels, at1_system_labels, at1_item_names, at1_label_pairs);
      if (native == 2) return;
      if (native == 1) {
        c.r[4].d[0] = c.r[23].d[0];
        c.r[31].d[0] = 0x0013233Cu;
        if (depth < kMaxDepth) unit_0001(c, 259u, depth + 1u);
        else { c.pc = 0x0010694Cu; return; }
        if (c.pc != 0x0013233Cu) [[unlikely]] return;
        goto L_0013233C;
      }
    }
'''

DIALOGUE_DECLARATIONS = '''namespace ps2::at1_ui_text {
bool begin_dialogue(Cpu &, std::span<const MenuCodepoint>);
bool dialogue_glyph(Cpu &);
int finish_dialogue(Cpu &, bool, std::span<const MenuCodepoint>);
}
'''
DIALOGUE_EDITS = {
    '    { const bool t = c.r[4].d[0] == 0ull; c.r[16].d[0] = c.r[5].d[0] + 0ull;  if (t) { goto L_001324FC; } }\n':
        ('    { const bool t = c.r[4].d[0] == 0ull; c.r[16].d[0] = c.r[5].d[0] + 0ull;  if (t) { goto L_001324FC; } }\n',
         'L_AT1_DIALOGUE_RETRY:\n'),
    '    st8((c.r[29].w[0] + 28u), static_cast<std::uint8_t>(0u));\n'
    '    c.budget -= 7;\n'
    '    { c.r[31].sd[0] = static_cast<std::int32_t>(0x00132378u);':
        ('    c.budget -= 7;\n',
         '    if (ps2::at1_ui_text::begin_dialogue(c, at1_label_pairs)) goto L_001323A8;\n'),
    'L_00131F64:\n': ('L_00131F64:\n', '    if (ps2::at1_ui_text::dialogue_glyph(c)) return;\n'),
    'L_001324D4:\n': ('L_001324D4:\n', '''    { const int native = ps2::at1_ui_text::finish_dialogue(c, false, at1_label_pairs);
      if (native == 2) goto L_001324FC;
      if (native == 3) goto L_AT1_DIALOGUE_RETRY;
      if (native == 1) {
        c.r[4].d[0] = c.r[17].d[0];
        c.r[31].d[0] = 0x001324E0u;
        if (depth < kMaxDepth) unit_0001(c, 259u, depth + 1u);
        else { c.pc = 0x0010694Cu; return; }
        if (c.pc != 0x001324E0u) [[unlikely]] return;
        goto L_001324E0;
      }
    }
'''),
    'L_001324E0:\n': ('L_001324E0:\n',
        '''    { const int native = ps2::at1_ui_text::finish_dialogue(c, true, at1_label_pairs);
      if (native == 2) goto L_001324FC;
      if (native == 3) goto L_AT1_DIALOGUE_RETRY;
    }
'''),
}
DIALOGUE_AOT = (
    ('000C', 0x131f64, 0x13233c, '6d875af2df94b0fc2a88905e245a3196ad7c8dd8a068719b0baa8d007be8484f'),
    ('000C', 0x133128, 0x13336c, '18fbd06d06012ad99b4737b52ec585668627e4e2e7c6f1450a4575a8147734ae'),
    ('000F', 0x13e7bc, 0x13e918, '270fdb428a43f672bfc8cc8e3c720db01ed94cebd8966404b9bce781734e6208'),
)


# The production desktop-pointer stage adds two pinned finish callbacks in
# the common balloon owner before this UI stage. Admit that exact body too.
DIALOGUE_DESKTOP_AOT_SHA = '285b9ebb1b290116736f95db066b6c4fbbc3c24212f200a0da2ce4f573040af8'


def validate_dialogue_draw(sources, image):
    for unit, lo, hi, digest in DIALOGUE_AOT:
        source = sources[f'unit_{unit}.cpp']
        begin, end = f'L_{lo:08X}:\n', f'L_{hi:08X}:\n'
        if source.count(begin) != 1 or source.count(end) != 1:
            raise ValueError(f'native dialogue owner AOT drift at {lo:08X}')
        observed = sha(source[source.index(begin):source.index(end)].encode())
        if observed != digest and (lo != 0x13e7bc or observed != DIALOGUE_DESKTOP_AOT_SHA):
            raise ValueError(f'native dialogue owner AOT drift at {lo:08X}')
    source = sources['unit_000C.cpp']
    table = re.search(r'const std::uint16_t entries_000C\[4096\] = \{(.*?)\n\};', source, re.S)
    values = [int(value) for value in re.findall(r'\d+', table.group(1))] if table else []
    if (len(values) != 4096 or values[(0x1324e0-0x130000)//4] != 193 or
            source.count('case 193u: goto L_001324E0;') != 1 or
            any(image.u32(site) != (0x0c000000 | target >> 2)
                for site, target in ((0x13e8b8, 0x13233c), (0x13e9b8, 0x13e7bc)))):
        raise ValueError('native dialogue caller/flush continuation drift')


def instrument_dialogue_draw(source):
    for seam, (after, insert) in DIALOGUE_EDITS.items():
        if source.count(seam) != 1 or insert in source:
            raise ValueError('native dialogue insertion seam drift')
        source = source.replace(seam, seam.replace(after, after + insert, 1), 1)
    return source


def inverse_dialogue_draw(source):
    for _, insert in DIALOGUE_EDITS.values():
        if source.count(insert) != 1:
            raise ValueError('native dialogue inverse seam drift')
        source = source.replace(insert, '', 1)
    return source


def menu_draw_prefix(profile, image, system):
    # JALs authenticating the live saved-return chain in the native owner.
    for address, target in ((0x117638, 0x13233c), (0x1163ec, 0x116588), (0x119074, 0x1163b0),
                            (0x2bedec, 0x119060), (0x11e4e0, 0x119060), (0x11e428, 0x11e444),
                            (0x2cda88, 0x11e3d4), (0x2c0700, 0x185120), (0x2c09b0, 0x1163b0),
                            (0x2c18ec, 0x2c0624), (0x2c22cc, 0x2c189c), (0x327d2c, 0x2c22a4),
                            (0x2bf68c, 0x2c189c)):
        if image.u32(address) != (0x0c000000 | (target >> 2)):
            raise ValueError('native menu label caller drift')
    card = 0x418230
    name = card + 2 * 48
    if (image.u32(0xa2cdc8) != 0x2c06f4 or image.u32(0x96814c) != 0x117164 or
            [image.u32(card + o) for o in (0,12,16,20)] != [0x411020,14,192,94] or
            [image.u32(name + o) for o in (4,12,16,20,24)] != [0x90011,15,0,0,0x94d2b8]):
        raise ValueError('native Items target card/name template drift')
    # Inventory's mode-3 type-15 name is built from the item resolver
    # and rendered through the *ranged* list, not the vtable-adjacent list.
    for address, target in ((0x2c4974, 0x31adf4), (0x31adfc, 0x142730),
                            (0x142784, 0x142338), (0x142650, 0x116420),
                            (0x1426b0, 0x116420), (0x116478, 0x116588),
                            (0x142400, 0x11e274), (0x31b0c8, 0x2d81e4), (0x31b720, 0x2d81e4),
                            (0x2c4b3c, 0x31bf00), (0x31b92c, 0x31ad94),
                            (0x31bf30, 0x142ca8), (0x142cf0, 0x142d70)):
        if image.u32(address) != (0x0c000000 | (target >> 2)):
            raise ValueError('native inventory name caller/producer drift')
    if image.u32(0x11e184) != 0xadee0018 or image.u32(0x31b0d0) != 0xae220004:
        raise ValueError('native inventory name pointer store drift')
    if (struct.unpack('<5I', image.read(0x31ad94, 20)) != (0x848f0004, 0x278eb0c0, 0x01ee7821, 0x03e00008, 0x91e20000) or
            image.read(0xa79b30, 8) != bytes((2, 2, 5, 5, 4, 0, 0, 0)) or
            struct.unpack('<6I', image.read(0x58f058 + 3*24, 24)) != (0x4207b0, 10, 4, 4, 6, 46) or
            struct.unpack('<4I', image.read(0x31bf20, 16)) != (0x26240010, 0x86250004, 0x86270006, 0x26280900) or
            struct.unpack('<7I', image.read(0x142dbc, 28)) != (0xae110000, 0xae12000c, 0xae130010, 0xae140014,
                                                               0xae150018, 0xae16001c, 0xae170024) or
            image.u32(0x31b080) != 0xa6134fc0 or image.u32(0x31b098) != 0x26310900):
        raise ValueError('native inventory mode-3 factory/command arena drift')
    # Slot 1/type 2 writes the packed tint, not the decimal amount.
    if (struct.unpack('<5I', image.read(0x31b7c4, 20)) != (0xa68f0020, 0xa6910022, 0x3c0f433d, 0x35efde80, 0xae8f0024) or
            image.u32(0x968160) != 0x117648):
        raise ValueError('native inventory quantity command/consumer drift')
    for index in range(10):
        name = 0x4208d0 + index * 4 * 48
        quantity = name + 48
        digit = 0x40ce90 + index * 20
        uv0, uv1 = struct.unpack('<h2xh', image.read(digit + 2, 6))
        if ([image.u32(name + o) for o in (0,4,12,16,20)] != [0xc265b0, (19+24*index)*65536+63, 15, 0, 0] or
                [image.u32(quantity + o) for o in (0,4,12)] != [0x40ce90, (20+24*index)*65536+250, 20] or
                uv1 - uv0 + 1 != 12):
            raise ValueError('native inventory name/quantity geometry drift')
    table = profile.menu_evidence['label_table']
    rows = [struct.unpack('<II', image.read(int(table['address'], 16) + i * 8, 8))
            for i in range(table['rows'])]
    if [i for _, i in rows] != list(range(4,18)):
        raise ValueError('native field menu ID order drift')
    stock = system['widgets']
    for offset in system['layout']['choices']:
        if int.from_bytes(image.read(stock + offset - 12, 2), 'little') != 16:
            raise ValueError('native System value widget is not type 16')
    # The retail list authenticates character identities, not pixels/metrics.
    # Keep CP932 decoding exact and deterministic even on non-Windows builders.
    codepoints = {}
    for pair in sorted(set(struct.unpack('>2279H', image.read(0x644ef0, 4558)))):
        try:
            text = pair.to_bytes(2, 'big').decode('cp932')
        except UnicodeDecodeError:
            continue
        if len(text) == 1 and pair >= 0x8000:
            scalar = ord(text)
            if 0x20 <= scalar < 0xd800 or 0xf900 <= scalar <= 0xffff:
                codepoints[pair] = scalar

    def row(source):
        raw = image.read(source,17).split(b'\0',1)
        if len(raw)!=2 or not raw[0] or len(raw[0])%2:
            raise ValueError('native menu original is not a bounded plain C-string')
        pairs = struct.unpack(f'>{len(raw[0])//2}H',raw[0])
        if not all(p in codepoints for p in pairs):
            raise ValueError('native menu source pair missing from bound CP932 character map')
        return f'    {{{source}u, {{{", ".join(f"{p}u" for p in pairs)}}}}},\n'

    main = ''.join(row(source) for source, _ in rows)
    values = ''.join(row(source) for source in sorted({s for choice in system['choice_sources'] for s in choice}))
    names = ''.join(row(image.u32(0x6f2028 + slot * 4)) for slot in range(8))
    encoded = [f'{{0x{pair:04x}u,0x{scalar:04x}u}},' for pair, scalar in codepoints.items()]
    codec = '\n'.join('    ' + ' '.join(encoded[i:i+8]) for i in range(0, len(encoded), 8))
    return (DIALOGUE_DECLARATIONS + 'namespace {\nconstexpr ps2::at1_ui_text::MenuLabel at1_main_labels[]{\n' + main +
            '};\nconstexpr ps2::at1_ui_text::MenuLabel at1_system_labels[]{\n' + values +
            '};\nconstexpr ps2::at1_ui_text::MenuLabel at1_item_names[]{\n' + names +
            '};\nconstexpr ps2::at1_ui_text::MenuCodepoint at1_label_pairs[]{\n' + codec + '\n};\n}\n')


# Bounded original bodies: actor lookup and publication, both card owners,
# grid/list stack provenance, type-15 geometry and the draw continuation.
ITEM_NAMES_AOT = (
    ('006F', 0x2bf688, 0x2bf694, '0812aaaaf6db6e7e571e6e307144ed54ef4b33f1cd69bb43d4ff162f36226e6d'),
    ('0021', 0x185120, 0x185170, 'd0ef4216127030ccf5db6e71a76cacb13056dc8629b29c1066468b76bc03d9f7'),
    ('0070', 0x2c0624, 0x2c07c8, '451e9bb9b580dec262f5248322d847915810f78d3b0bf978ef4829c5db271273'),
    ('0070', 0x2c09a4, 0x2c09b8, '60d46ff7c5b2693653dcd95e077131d98c2e9dd030165a881f8cbe43afbe254f'),
    ('0070', 0x2c189c, 0x2c1928, 'e2ac3cb5a9247b4902c894b3c6b19a7983e34c0c059f58c2642dc40a4434dbf3'),
    ('0070', 0x2c22c8, 0x2c22e8, 'ca1045dd21988abfbf8a6ef03fb09b9d1ad6261adcf3267b0aa56db9a7fde0b0'),
    ('0005', 0x1163b0, 0x116420, '1ac40f29ea7014bccf61bab16cff81da9f7d0407ff0a64e00a8daeca34227b4e'),
    ('0005', 0x117164, 0x11724c, 'ff18e720ff92dce74c1e643dab0fed11584bfda75ca1980981b117164f7dca83'),
    ('0005', 0x117638, 0x117648, 'a09846d8eb0da547c4c758feb1794d28527db0b33ace224fde34c59727475ae4'),
)


def validate_item_names(sources):
    for unit, lo, hi, digest in ITEM_NAMES_AOT:
        source = sources.get(f'unit_{unit}.cpp', '')
        begin, end = f'L_{lo:08X}:\n', f'L_{hi:08X}:\n'
        if source.count(begin) != 1 or source.count(end) != 1:
            raise ValueError(f'native actor card AOT drift at {lo:08X}')
        body = source[source.index(begin):source.index(end)]
        if lo == 0x2c22c8:
            # recipe_pointer observes the Items-grid return in production.
            # Invert only that exact predecessor at its original label, in
            # this validation copy. Keep the emitted unit byte-for-byte.
            label = 'L_002C22D4:\n'
            observe = ('    ps2::at1_desktop_pointer::session().items_target_observe(c, 0x2c22d4u, '
                       'std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n')
            body = body.replace(label + observe, label, 1)
        if sha(body.encode()) != digest:
            raise ValueError(f'native actor card AOT drift at {lo:08X}')


HELP_AOT = (
    ('0073', 0x2ccc60, 0x2ccdf0, 'cf21c7e4e65c0ee03df1c24d9a5f4ed81a2bdec6670c230a173334941359f278'),
    ('0005', 0x117164, 0x11724c, 'ff18e720ff92dce74c1e643dab0fed11584bfda75ca1980981b117164f7dca83'),
)
HELP_INCLUDE = '#include "at1_help_layout.hpp"\n'
HELP_LABEL = 'L_001171BC:\n'
HELP_MEASURE = '''    if (ps2::at1_help_layout::prepare(c)) {
        set32(c.r[4], c.r[29].w[0] + 464u);
        c.r[31].sd[0] = static_cast<std::int32_t>(0x001171BCu);
        if (depth < kMaxDepth) unit_000C(c, 221u, depth + 1u);
        else { c.pc = 0x00132AF0u; return; }
        if (c.pc != 0x001171BCu) [[unlikely]] return;
        goto L_001171BC;
    }
'''


def validate_help(sources, image):
    for unit, begin, end, digest in HELP_AOT:
        source = sources[f'unit_{unit}.cpp']
        lo, hi = f'L_{begin:08X}:\n', f'L_{end:08X}:\n'
        if (source.count(lo) != 1 or source.count(hi) != 1 or
                sha(source[source.index(lo):source.index(hi)].encode()) != digest):
            raise ValueError('illustrated Help complete AOT body drift')
    for unit, pc, entry in (('0005', 0x1171bc, 201), ('000C', 0x132af0, 221)):
        source = sources[f'unit_{unit}.cpp']
        table = re.search(r'const std::uint16_t entries_' + unit + r'\[4096\] = \{(.*?)\n\};', source, re.S)
        values = [int(value) for value in re.findall(r'\d+', table.group(1))] if table else []
        if (len(values) != 4096 or values[(pc & 0x3fff) >> 2] != entry or
                source.count(f'case {entry}u: goto L_{pc:08X};') != 1):
            raise ValueError('illustrated Help measure/continuation dispatch drift')
    for pc, target in ((0x2ccde8, 0x11e3d4), (0x11e428, 0x11e444), (0x11e4e0, 0x119060),
                       (0x119074, 0x1163b0), (0x1163ec, 0x116588), (0x1171b4, 0x116510)):
        if image.u32(pc) != 0x0c000000 | target >> 2:
            raise ValueError('illustrated Help source caller drift')
    for addr, size, digest in (
        (0x891280, 7120, '749969c4818037c5c88f29be5a9ea35776268572ac806215d4b66c7e525a0c38'),
        (0x435990, 96, '20666731c62d8ce9d321d5c31e33426b5e68f82bf8987e48bcd2e4182b7806a0'),
        (0x416908, 2100, '558340a6fe5526c9d3d044384f12ae695091b9bd0ca04c802d81026ff2ced4f2'),
    ):
        if sha(image.read(addr, size)) != digest:
            raise ValueError('illustrated Help source table/widget/sprite drift')


def instrument_help(source):
    unit_include = '#include "units.hpp"\n'
    if source.count(HELP_LABEL) != 1 or HELP_INCLUDE in source or source.count(unit_include) != 1:
        raise ValueError('illustrated Help post-constructor seam drift')
    return source.replace(unit_include, unit_include + HELP_INCLUDE, 1).replace(HELP_LABEL, HELP_LABEL + HELP_MEASURE, 1)


def validate_menu_draw(source):
    begin, end = 'L_0013233C:\n', 'L_00132510:\n'
    if (source.count(begin) != 1 or source.count(end) != 1 or
            sha(source[source.index(begin):source.index(end)].encode()) !=
            'b2a2fc59df28f1889cc153374fbbb0c2ddc58da248d622219bb1fe4b9057bae7'):
        raise ValueError('native menu original draw body drift')
    table = re.search(r'const std::uint16_t entries_000C\[4096\] = \{(.*?)\n\};', source, re.S)
    values = [int(value) for value in re.findall(r'\d+', table.group(1))] if table else []
    if len(values)!=4096 or values[(0x13233c-0x130000)//4]!=182 or source.count('case 182u: goto L_0013233C;')!=1:
        raise ValueError('native menu flush/resume dispatch drift')


def inverse_menu_draw(source, prefix):
    if source.count(prefix) != 1 or source.count(MENU_DRAW) != 1:
        raise ValueError('native menu draw inverse seam drift')
    return inverse_dialogue_draw(source.replace(prefix, '', 1).replace(MENU_DRAW, '', 1))


PAGE_BODY_NAMES = frozenset((
    'system_initializer', 'system_update', 'system_draw', 'system_wrapper',
    'selector_initializer', 'selector_reset', 'selector_dimensions', 'selector_cells',
    'selector_update', 'selector_runtime', 'widget_runtime', 'widget_attach', 'text_widget_constructor', 'text_widget_case',
    'widget_list_draw', 'packet_flush', 'widget_pixel_wrapper', 'glyph_packet',
))


def system_page_binding(profile, image):
    # Title Options is a distinct call site of the same original wrapper.
    # Do not derive permission from an arbitrary extra return address.
    title_words = {2964912: 666760800, 2965080: 201650958, 2964804: 202061481, 2939556: 666761664}
    for address, word in title_words.items():
        if image.u32(address) != word:
            raise ValueError('Title Options source caller/frame drift')
    def u16(address): return int.from_bytes(image.read(address,2),"little")
    evidence = profile.menu_evidence
    proof = evidence['system_menu']['pc_page']
    spans = {s['name']: s for s in evidence['source_spans']}
    if set(proof['bodies']) != PAGE_BODY_NAMES or not PAGE_BODY_NAMES <= spans.keys():
        raise ValueError('System PC page complete consumer binding missing')
    for name, pin in proof['bodies'].items():
        s = spans[name]
        raw = image.read(int(s['begin'], 16), int(s['end'], 16) - int(s['begin'], 16))
        if sha(raw) != pin['source_sha256']:
            raise ValueError('System PC page complete source body drift: ' + name)
    info = inspect_system_menu(image, evidence)
    widgets = system_widget_binding(profile, image)

    def operand(name, index, opcode, rs, rt, signed=False):
        word = image.u32(int(spans[name]['begin'], 16) + index * 4)
        if (word >> 26, word >> 21 & 31, word >> 16 & 31) != (opcode, rs, rt):
            raise ValueError('System PC page operand form drift: ' + name)
        value = word & 0xffff
        return value - 0x10000 if signed and value & 0x8000 else value

    # Source instruction positions, not a second independent address table.
    row_offset = operand('selector_dimensions', 5, 41, 15, 6)
    flags_offset = operand('selector_reset', 0, 37, 4, 15)
    init_begin = int(spans['system_initializer']['begin'], 16)
    sites = {s['name']: int(s['address'], 16) for s in evidence['system_menu']['instruction_sites']}
    row_template = evidence['widget_template']
    text = image.read(int(row_template['address'], 16) + row_template['index'] * row_template['stride'], 48)
    if sha(text) != proof['text_widget_sha256'] or struct.unpack_from('<H', text, 12)[0] != 15:
        raise ValueError('System PC page original text widget drift')
    if operand('glyph_packet', 36, 9, 0, 15) != 0x156:
        raise ValueError('System native UI original glyph packet context drift')
    input_address = (operand('system_update', 21, 15, 0, 15) << 16) + operand(
        'system_update', 22, 9, 15, 14, True)
    # Retail System's normal plate, purple selection, bevel and mirrored arrows.
    # Bind the actual records and ensure their complete sprite tables are file-backed.
    chrome = [image.read(widgets['widgets'] + i * 48, 48) for i in (1, 2, 4, 5, 6)]
    for record, kind, sprites in zip(chrome, (11, 11, 25, 0, 3), (9, 9, 9, 1, 1)):
        descriptor, = struct.unpack_from('<I', record)
        if not descriptor or struct.unpack_from('<H', record, 12)[0] != kind:
            raise ValueError('System PC page original chrome widget drift')
        image.read(descriptor, 20 * sprites)
    # The large Sound panel is the authored information well, not another
    # option. Reuse its nine-slice plate and caption anchor, not the speaker art.
    sound = widgets['widgets'] + 40 * 48
    caption = widgets['widgets'] + 44 * 48
    if image.u32(sound) != struct.unpack_from('<I', chrome[0])[0] or u16(sound + 12) != 11:
        raise ValueError('System PC page original information well drift')
    help_layout = [u16(sound + 4), image.u32(sound + 16),
                   u16(caption + 4) - u16(sound + 4), u16(caption + 6) - u16(sound + 6)]
    # Widget 43 selects the three tall Sound-frame columns (not the speaker
    # widgets or its later variants). AT_CONFIG_PARTS has distinct 8-texel
    # cap bands; keep them at 1:1, resize only the middle in the draw consumer.
    edge = sound + 3 * 48
    source = image.u32(edge)
    if u16(edge + 12) != 25 or image.read(edge + 4, 8) != image.read(sound + 4, 8):
        raise ValueError('System Sound frame widget drift')
    columns = [struct.unpack('<10H', image.read(source + 20*i, 20)) for i in range(3)]
    height = image.u32(sound + 20)
    cap = 8
    if height <= 2*cap or any(
        col[0] != u16(image.u32(sound)) or col[2] != 0 or col[4] != height-1 or
        col[3]-col[1]+1 != col[5] or col[6] != height or any(col[7:]) for col in columns
    ):
        raise ValueError('System Sound frame source slice drift')
    frame = bytearray()
    for first, end in ((0,cap),(cap,height-cap),(height-cap,height)):
        for tex,u0,_,u1,_,width,_,z,x,y in columns:
            frame += struct.pack('<10H',tex,u0,first,u1,end-1,width,end-first,z,x,y)
    return {
        'global_pointer': widgets['global_pointer'], 'owner_bytes': info['owner_stack_bytes'],
        'stack_floor': (image.memory_end + 15) & ~15,
        'wrapper_caller': sites['dispatch_call'] + 8,
        'wrapper_return_offset': operand('system_wrapper', 4, 63, 29, 31),
        'init_continuation': init_begin + 15 * 4, 'init_caller': sites['init_call'] + 8,
        'update_continuation': sites['selector_update'] + 8,
        'update_caller': sites['update_call'] + 8,
        'prepare_continuation': widgets['continuation'],
        'selector_offset': info['selector_offset'], 'selected_offset': info['selected_index_offset'],
        'rows_offset': info['selector_offset'] + row_offset,
        'flags_offset': info['selector_offset'] + flags_offset,
        'input': input_address, 'widgets': widgets['widgets'], 'widget_bytes': widgets['widget_bytes'],
        'native_list_resume': int(spans['widget_list_draw']['begin'], 16) + 13 * 4,
        'native_list_caller': int(spans['widget_pixel_wrapper']['begin'], 16) + 7 * 4,
        'fade': (operand('text_widget_constructor', 21, 15, 0, 15) << 16) +
                operand('text_widget_constructor', 22, 36, 15, 15, True),
        'text_widget': list(text),
        # Six caption widgets in the exact source-pinned System template. The
        # snapshot later authenticates bytes AND actual emitted sprite packets.
        'root_label_indices': [0, 7, 14, 21, 30, 39],
        'root_label_widgets': list(b''.join(image.read(widgets['widgets']+i*48,48)
                                          for i in (0,7,14,21,30,39))),
        'root_label_sprites': list(b''.join(image.read(image.u32(widgets['widgets']+i*48),20)
                                          for i in (0,7,14,21,30,39))),
        'root_arrow_indices': [i+d for i in widgets['layout']['arrows'] for d in (0,1)],
        'root_arrow_widgets': list(b''.join(image.read(widgets['widgets']+(i+d)*48,48)
                                          for i in widgets['layout']['arrows'] for d in (0,1))),
        'root_arrow_sprites': list(b''.join(image.read(image.u32(widgets['widgets']+(i+d)*48),20)
                                          for i in widgets['layout']['arrows'] for d in (0,1))),
        'root_meter_indices': [22,31],
        'root_meter_widgets': list(b''.join(image.read(widgets['widgets']+i*48,48) for i in (22,31))),
        'root_meter_sprites': list(b''.join(image.read(image.u32(widgets['widgets']+i*48),180) for i in (22,31))),
        'root_meter_layout': [component for i in (22,31) for component in (
            image.u32(widgets['widgets']+i*48+16)-u16(image.u32(widgets['widgets']+i*48)+10)-u16(image.u32(widgets['widgets']+i*48)+50),
            image.u32(widgets['widgets']+i*48+20)-u16(image.u32(widgets['widgets']+i*48)+12)-u16(image.u32(widgets['widgets']+i*48)+132),
            u16(widgets['widgets']+(i+2)*48+4)-u16(widgets['widgets']+i*48+4)-u16(image.u32(widgets['widgets']+i*48)+10),
            widgets['layout']['extent'])],
        'settings': widgets['settings'],
        'title_wrapper_caller': 0x2d3d4c,
        'pc_chrome': list(b''.join(chrome)),
        'pc_origin_x': info['widget_template']['origin'][0],
        'pc_help': help_layout,
        'pc_help_frame': list(frame),
    }


def system_page_prefix(binding):
    lines = ['namespace {', 'constexpr ps2::at1_system_menu::PageBinding at1_system_page_binding{']
    for name, value in binding.items():
        rendered = '{{' + ', '.join(f'{x}u' for x in value) + '}}' if isinstance(value, list) else f'{value}u'
        lines.append(f'    .{name} = {rendered},')
    return '\n'.join(lines + ['};', '}', ''])


def page_selector_original(source):
    """Authenticate known upstream selector edits without changing output bytes.

    Desktop recipe owns cancel/quantity reads, while battle wraps confirm and
    ring navigation. Recover the complete pinned raw unit and replay the exact
    producers; never strip arbitrary observer calls from a consumer body.
    """
    import instrument_battle_pointer_units as battle
    import instrument_recipe_pointer_units as recipe

    name = 'unit_0007.cpp'

    def original(text):
        if sha(text.encode()) == recipe.UNIT_SHA256[name]:
            return text
        return recipe.desktop_selector_original(text)

    if not source.startswith(battle.INCLUDE):
        return original(source)
    return original(battle.selector_predecessor(source))


def page_glyph_original(source):
    """Recover the exact pinned pre-wide unit, preserving wide output untouched."""
    import instrument_widescreen_units as wide

    name = 'unit_000C.cpp'
    try:
        source = wide.floor_camera_original(source, name)
    except ValueError as error:
        raise ValueError('System glyph floor camera predecessor drift') from error
    if not source.startswith(wide.INCLUDE):
        raise ValueError('System glyph predecessor is not the wide producer')
    raw = source[len(wide.INCLUDE):]
    for pc, unit, lo, hi, base, offset, expression in wide.VALUE_SITES:
        if unit != '000C':
            continue
        start, end = f'L_{lo:08X}:\n', f'L_{hi:08X}:\n'
        if raw.count(start) != 1 or raw.count(end) != 1:
            raise ValueError('System glyph wide boundaries drift')
        a, b = raw.index(start), raw.index(end)
        old = f'    st64((c.r[{base}].w[0] + {offset}u), c.r[14].d[0]);\n'
        new = wide.observed_store(old, wide.SESSION + '.' + expression)
        if raw[a:b].count(new) != 1:
            raise ValueError(f'System glyph wide XYZ seam drift {pc:08X}')
        raw = raw[:a] + raw[a:b].replace(new, old, 1) + raw[b:]
    for pc, src in wide.FALLBACK_SITES:
        load = f'    ld128((c.r[{src}].w[0]) & ~15u, c.r[15]);\n'
        store = '    st128((c.r[14].w[0] + 16u) & ~15u, c.r[15]);\n'
        old = load + store
        new = load + wide.observed_store(store, f'{wide.SESSION}.observe_text_cache_miss(c)')
        if raw.count(new) != 1:
            raise ValueError(f'System glyph wide fallback seam drift {pc:08X}')
        raw = raw.replace(new, old, 1)
    if sha(raw.encode()) != wide.COMPOSITION_UNITS[name]:
        raise ValueError('System glyph complete predecessor unit drift')
    return raw


def validate_page_aot(profile, sources):
    # Exact original meter wrapper, initializer and nine-slice dispatch.
    source=sources.get('unit_0005.cpp','');begin='L_00116D20:\n';end='L_00116DEC:\n'
    if source.count(begin)!=1 or source.count(end)!=1 or sha(source[source.index(begin):source.index(end)].encode())!='f04b00e850fc07b13ffc36d02f137cb58ac665ca32348cd565ce612e695dafbb':
        raise ValueError('System meter source boundary drift 0005:116d20')
    source=sources.get('unit_0007.cpp','');begin='L_0011FBF0:\n';end='L_0011FC64:\n'
    if source.count(begin)!=1 or source.count(end)!=1 or sha(source[source.index(begin):source.index(end)].encode())!='5be1dd6f4b6b3324c0a58067701a88b7d5fdf6b335c2445222e49501aeed838e':
        raise ValueError('System meter source boundary drift 0007:11fbf0')
    source=sources.get('unit_0007.cpp','');begin='L_0011FDD0:\n';end='L_0011FF10:\n'
    if source.count(begin)!=1 or source.count(end)!=1 or sha(source[source.index(begin):source.index(end)].encode())!='e2b5cde7ed5a3f8c78f2b70b41d36e5c157bbfeaae28ffa276b24edd11aac8f8':
        raise ValueError('System meter source boundary drift 0007:11fdd0')
    source=sources.get('unit_0008.cpp','');begin='L_00120CEC:\n';end='L_00120F24:\n'
    if source.count(begin)!=1 or source.count(end)!=1 or sha(source[source.index(begin):source.index(end)].encode())!='5f0e675a1f0d95ce149cbeb023b3aed96c5d9222102ea6764d134fde17c0ca10':
        raise ValueError('System meter source boundary drift 0008:120cec')
    # Native flush/resume uses existing direct AOT entries. A body pin alone
    # does not authenticate the separate generated dispatch table.
    for unit, pc, entry in (('0001', 0x10694c, 259), ('0005', 0x1163e4, 137)):
        source = sources.get(f'unit_{unit}.cpp', '')
        marker = f'case {entry}u: goto L_{pc:08X};'
        table = re.search(r'const std::uint16_t entries_' + unit + r'\[4096\] = \{(.*?)\n\};', source, re.S)
        values = [int(value) for value in re.findall(r'\d+', table.group(1))] if table else []
        base = 0x100000 + int(unit, 16) * 0x4000
        if source.count(marker) != 1 or len(values) != 4096 or values[(pc - base) // 4] != entry:
            raise ValueError('System native UI flush/resume AOT dispatch drift')
    spans = {s['name']: s for s in profile.menu_evidence['source_spans']}
    originals = {}
    for name, pin in profile.menu_evidence['system_menu']['pc_page']['bodies'].items():
        s = spans[name]
        unit = f"unit_{s['unit']}.cpp"
        source = originals.get(unit, sources.get(unit, ''))
        label, end = (f'L_{int(s[key], 16):08X}:\n' for key in ('begin', 'end'))
        if source.count(label) != 1 or source.count(end) != 1:
            raise ValueError('System PC page missing/duplicate AOT consumer: ' + name)
        body = source[source.index(label):source.index(end)]
        if sha(body.encode()) != pin['aot_sha256'] and unit in ('unit_0007.cpp', 'unit_000C.cpp') and unit not in originals:
            try:
                recover = page_selector_original if unit == 'unit_0007.cpp' else page_glyph_original
                source = originals[unit] = recover(source)
            except ValueError as error:
                raise ValueError('System PC page complete AOT body drift: ' + name) from error
            body = source[source.index(label):source.index(end)]
        if sha(body.encode()) != pin['aot_sha256']:
            raise ValueError('System PC page complete AOT body drift: ' + name)


def page_insertions(profile):
    spans = {s['name']: s for s in profile.menu_evidence['source_spans']}
    sites = {s['name']: int(s['address'], 16) for s in profile.menu_evidence['system_menu']['instruction_sites']}
    return {
        int(spans['system_wrapper']['begin'], 16):
            '    ps2::at1_system_menu::reserve_page(c, at1_system_page_binding);\n',
        int(spans['system_initializer']['begin'], 16) + 15 * 4:
            '    ps2::at1_system_menu::initialize_page(c, at1_system_page_binding);\n',
        sites['selector_update'] + 8:
            '    if (ps2::at1_system_menu::update_page(c, at1_system_page_binding)) goto L_002CD84C;\n',
        int(spans['system_widget_values']['begin'], 16):
            '    if (ps2::at1_system_menu::prepare_page(c, at1_system_menu_binding, at1_system_page_binding)) return;\n',
        int(spans['system_draw']['begin'], 16) + 8 * 4:
            '    ps2::at1_system_menu::decorate_page(c, at1_system_page_binding);\n',
    }


def page_mouse_reads(source, inverse=False):
    # Complete System update is already source/AOT pinned by validate_page_aot.
    # Change only its twelve explicit pressed-word reads, never shared pad RAM.
    begin, end = 'L_002CD43C:\n', 'L_002CD84C:\n'
    if source.count(begin)!=1 or source.count(end)!=1:
        raise ValueError('System mouse input boundary drift')
    a,b=source.index(begin),source.index(end)
    body=source[a:b]
    for mask in (128,32):
        original=('set32(c.r[15], ld32((c.r[14].w[0] + 8u)));\n'
                  f'    c.r[15].d[0] = c.r[15].d[0] & {mask}ull;')
        replaced=(f'set32(c.r[15], ps2::at1_system_menu::mouse_pressed(c, at1_system_page_binding, '
                  f'ld32((c.r[14].w[0] + 8u)), {mask}u));\n'
                  f'    c.r[15].d[0] = c.r[15].d[0] & {mask}ull;')
        old,new=(replaced,original) if inverse else (original,replaced)
        if body.count(old)!=6:
            raise ValueError('System mouse pressed read count/form drift')
        body=body.replace(old,new)
    for pc,setting in ((0x2cd694,4),(0x2cd74c,3)):
        original=f'L_{pc:08X}:\n    set32(c.r[15], c.r[15].w[0] + 1u);'
        replaced=f'L_{pc:08X}:\n    set32(c.r[15], ps2::at1_system_menu::mouse_level(c, at1_system_page_binding, c.r[15].w[0] + 1u, {setting}u));'
        old,new=(replaced,original) if inverse else (original,replaced)
        if body.count(old)!=1:raise ValueError('System absolute volume seam drift')
        body=body.replace(old,new,1)
    return source[:a]+body+source[b:]


def instrument_page(source, profile):
    for pc, call in page_insertions(profile).items():
        label = f'L_{pc:08X}:\n'
        if source.count(label) != 1:
            raise ValueError('System PC page missing/duplicate insertion seam')
        source = source.replace(label, label + call, 1)
    # Keep the original restoration in place. Release the *additional* stack
    # reservation afterwards, including initialized-page refusal and reset.
    original = 'set32(c.r[29], c.r[29].w[0] + 1600u);  c.pc = t; return; }'
    release = 'ps2::at1_system_menu::release_page(c, at1_system_page_binding); '
    if source.count(original) != 1:
        raise ValueError('System PC page wrapper restoration seam drift')
    return page_mouse_reads(source.replace(original, original.replace('c.pc = t;', release + 'c.pc = t;'), 1))


ACTOR_TEXT_INCLUDE='#include "at1_text_overlay.hpp"\n'
ACTOR_LIST_BEGIN='    ps2::at1_text::observe(c, 0x001163E4u);\n'
ACTOR_LIST_END='    ps2::at1_text::observe(c, 0x001163F4u);\n'


def native_list_insertion():
    # Existing real label is a resumable generated entry; keep the original
    # saved caller and epilogue. No synthetic PC-only redirection or host overlay.
    return ACTOR_LIST_BEGIN + '''    c.r[4].d[0] = c.r[19].d[0]; // 1163E4 argument, including a restored native flush
    { const int native = ps2::at1_system_menu::draw_native_list(c, at1_system_page_binding);
      if (native == 2) goto L_00116404;
      if (native == 1) {
        c.r[4].d[0] = c.r[19].d[0];
        c.r[31].sd[0] = static_cast<std::int32_t>(0x001163E4u);
        if (depth < kMaxDepth) unit_0001(c, 259u, depth + 1u);
        else { c.pc = 0x0010694Cu; return; }
        if (c.pc != 0x001163E4u) [[unlikely]] return;
        goto L_001163E4;
      }
    }
''' + battle_number_list_insertion()


BATTLE_NUMBER_INCLUDE = '#include "at1_battle_numbers_source.hpp"\n'

# Native HP/MP/Burst replaces whole list groups before any formatter or GIF
# packet is authored. Pin the live callers and every bypassed state-writing
# helper, including the existing flush/return boundary, to that contract.
BATTLE_NUMBER_AOT = (
    ('0001', 0x10694c, 0x106a0c, '05ed51bdc2c573ae2f01b4d99d0262984b61fde7269e15463cc82df4512761be'),
    ('0003', 0x10d908, 0x10d980, '58e2d605f08407940fd839b182f3bc7863dd4ffcc5e4dc47296976190d9a863d'),
    ('0003', 0x10e6b8, 0x10e79c, '9a5eded765be97928f5e943edfc47b747e82aa820e166686977e58c4d8625288'),
    ('0003', 0x10ecdc, 0x10ed04, '8d41ab5ce309031b069a9e27307d19ecbb29a12cffca6b9767fac0d5bc7c029d'),
    ('0004', 0x112afc, 0x112b9c, 'af6a706c442fcc22f2b06d1aa58f75748595c3d848ad7061da9597b767661c82'),
    ('0004', 0x113700, 0x113784, '8a2e3292140c5748b210192ceca6b9d7a79391f9eeb3611841040be083daec87'),
    ('0005', 0x1147e8, 0x114a28, 'a5692f1b0b809a0dd764889fb0e979dc41e356ff51f6926f4d03c2d531fd7912'),
    ('0005', 0x114a28, 0x114a90, '5fecc598f01763a3c6ae7a6d21c48caf4e12a6ae09db058c7ed45d4b6dd4055c'),
    ('0005', 0x1163b0, 0x116420, '1ac40f29ea7014bccf61bab16cff81da9f7d0407ff0a64e00a8daeca34227b4e'),
    ('0005', 0x116588, 0x116690, 'c56cb6f5905a266890b5eae7345d4c83ba6dbcf70de6f84e2f234eff62fabfa3'),
    ('0005', 0x117648, 0x117864, 'b5df1a94b2ea1d6994289db639b3a1b290357af6208800ca5ee2d4af6273a689'),
    ('0006', 0x118240, 0x118250, '69ead6aca7f8a7506c707714e7f571622e88973639aaa783f591d6609ed04e9a'),
    ('0006', 0x118b24, 0x118b98, '70f0292ea7cb8b3b0ef1260b59aa88ec35340bc8b5ba158ee1e691cedd62a43c'),
    ('0006', 0x118fe4, 0x119088, '1be61bfa386b660a2ad4a3b17968acdddea7aa5bfbe6416da0ca3cd223291b04'),
    ('0006', 0x119978, 0x1199e4, '9c28e22075e1e100adf8e1e5e283b5b259c068c89b1b18eac506b523d5eda00a'),
    ('0006', 0x1199e4, 0x11a3e0, 'a0c3037ea21c66f783326ecf2ffad9b52aed3b58689b429f3f11e2438cc762fb'),
    ('0006', 0x11a870, 0x11a91c, '40bd67e0e95fa47520ce401ebf9f0b7b3b2e90e5ccead39272ce9ee0b9999d96'),
    ('0006', 0x11b744, 0x11b8f0, 'c37cb1aa73920904ea2956549ff12bf384a2ef459f8c5c79c5a1f8acab464f18'),
    ('0006', 0x11b90c, 0x11b958, '898aa04da2cf7a3ab03d03e34b1c6040b8c598eedb2568058d06b918d84a4163'),
    ('0006', 0x11b958, 0x11baf0, '8a282e76ac807b1b96fea1ab845bae6994f895a7b42a781f2c59d4ca9fbc82c4'),
    ('006E', 0x2b8bfc, 0x2b9134, 'ce81d0f4e005b203bd2cf713e8a35754264c7c4171d27163acfaa25eb904b660'),
    ('007D', 0x2f4fec, 0x2f50dc, '7ae4925ce2544669a0a3f292422f1063fcacb67c25d915b9eade41864f597664'),
    ('00B4', 0x3d25e8, 0x3d2680, '4d9be6b36d1951659f85646f7eb9c625f00aabf135cd91b523a57cfb21cbe52a'),
    ('00B5', 0x3d4950, 0x3d49a8, '1eb0448bcd6e8f81ba0348ae0b6dbec94da3e90cb07c9a163104b2c223c2ec12'),
)
BATTLE_NUMBER_DATA = (
    (0x4a2d78, 388, '6357a1917ca66d4cf81cbf7a4d7961bea2c938694aaf3df3c9c2f4fbcff13055'),
    (0x4a2f28, 676, 'c4ad33424fa397157cefbf5749eb178a44c0c7d8d2c0ee5ac044e7f8d8516659'),
    (0x4a2c28, 292, '12b91429feb3411b71f67dc00c74dd57a6c97841f48231c4c17c865756f9eac7'),
    (0x49da60, 220, '884aaa61c81ae17f8378a5e21717250a01c252129b2ef5589f0f25693b5a830e'),
    (0x49d6d8, 220, 'd408f8abb8866e7e230d25d10feb24ed7ff28455e05dca75c7f14245d1845198'),
    (0x40bee0, 17, 'c874d61fe303b71282aabb732b632e0403b4696f1a72d62c89d76045ef4a7db0'),
    (0x40c030, 48, 'b695a2b40408221782a52f5139286a38d771b452307a36a8a95ed200876c8b79'),
    (0x9680d8, 56, '8a8eea4a1b2faa53d9101ad9e6bd4af05d1ec4f6284ceb92bc90b7dd7239288b'),
    (0x968110, 220, '30dff7ed50f26638dc2184885147de34e464a857884d737e684f2bb6b0f2bb2d'),
    (0x97034c, 28, '81d5a328f79140a522fcdc0f6bd0c061c29805f5d0fd2e7c6e3a3fbabebe72cd'),
)


def battle_number_originals(sources):
    import instrument_recipe_pointer_units as recipe
    import instrument_widescreen_units as wide
    original = dict(sources)
    for name in ('unit_0003.cpp', 'unit_0005.cpp', 'unit_0006.cpp'):
        current = original[name]
        original[name] = (recipe.desktop_row_original(current)
                          if name == 'unit_0005.cpp' and current.startswith('#include "at1_desktop_pointer.hpp"\n')
                          else wide.composition_original(name, current))
    return original


def validate_battle_numbers(sources, image):
    for pc, word in ((0x1163e4,0x0200282d),(0x1163f4,0x26100030)):
        if struct.unpack('<I',image.read(pc,4))[0]!=word:
            raise ValueError('dialogue actor list ELF drift')
    original = battle_number_originals(sources)
    for unit, begin, end, digest in BATTLE_NUMBER_AOT:
        source = original[f'unit_{unit}.cpp']
        lo, hi = f'L_{begin:08X}:\n', f'L_{end:08X}:\n'
        if (source.count(lo) != 1 or source.count(hi) != 1 or
                sha(source[source.index(lo):source.index(hi)].encode()) != digest):
            raise ValueError(f'battle number complete AOT body drift {begin:08X}')
    for address, size, digest in BATTLE_NUMBER_DATA:
        if sha(image.read(address, size)) != digest:
            raise ValueError(f'battle number source data drift {address:08X}')
    for unit, pc, entry in (('0001', 0x10694c, 259), ('0005', 0x1163e4, 137)):
        source = original[f'unit_{unit}.cpp']
        table = re.search(r'const std::uint16_t entries_' + unit + r'\[4096\] = \{(.*?)\n\};', source, re.S)
        values = [int(value) for value in re.findall(r'\d+', table.group(1))] if table else []
        if (len(values) != 4096 or values[(pc & 0x3fff) >> 2] != entry or
                source.count(f'case {entry}u: goto L_{pc:08X};') != 1):
            raise ValueError('battle number flush/list resume dispatch drift')


def battle_number_list_insertion():
    return '''    { const unsigned native = ps2::at1_battle_numbers_source::draw_list(c);
      if (native >= 2) {
        set32(c.r[16], c.r[16].w[0] + (native-1)*48u);
        goto L_001163F4;
      }
      if (native == 1) {
        c.r[4].d[0] = c.r[19].d[0];
        c.r[31].sd[0] = static_cast<std::int32_t>(0x001163E4u);
        if (depth < kMaxDepth) unit_0001(c, 259u, depth + 1u);
        else { c.pc = 0x0010694Cu; return; }
        if (c.pc != 0x001163E4u) [[unlikely]] return;
        goto L_001163E4;
      }
    }
'''


def root_sprite_insertion():
    return '    ps2::at1_system_menu::observe_root_sprite(c, at1_system_page_binding);\n'


def root_meter_insertion():
    return '    ps2::at1_system_menu::observe_root_meter(c, at1_system_page_binding);\n'


def root_arrow_insertion():
    return '    ps2::at1_system_menu::observe_root_arrow(c, at1_system_page_binding);\n'


def native_list_original(source):
    """Undo exact current observer insertions, then require byte-identical replay."""
    raw=source
    has_help = HELP_INCLUDE in source or HELP_MEASURE in source
    if has_help:
        if raw.count('#include "units.hpp"\n'+HELP_INCLUDE)!=1 or raw.count(HELP_LABEL+HELP_MEASURE)!=1:
            raise ValueError('illustrated Help inverse seam drift')
        raw=raw.replace(HELP_INCLUDE,'',1).replace(HELP_LABEL+HELP_MEASURE,HELP_LABEL,1)
    if raw.count('#include "units.hpp"\n'+BATTLE_NUMBER_INCLUDE)!=1:
        raise ValueError('battle number native-list include drift')
    include = '#include "units.hpp"\n'+BATTLE_NUMBER_INCLUDE+ACTOR_TEXT_INCLUDE
    if raw.count(include)!=1:
        raise ValueError('dialogue actor list include drift')
    raw=raw.replace(include,'#include "units.hpp"\n',1)
    for label,insertion in (('L_00114A04:',root_sprite_insertion()),
                            ('L_001147C8:',root_arrow_insertion()),
                            ('L_00114F18:',root_meter_insertion()),
                            ('L_001163E4:',native_list_insertion()),('L_001163F4:',ACTOR_LIST_END)):
        wrapped=label+'\n'+insertion
        if raw.count(wrapped)!=1: raise ValueError('native-list inverse seam drift')
        raw=raw.replace(wrapped,label+'\n',1)
    if instrument_native_list(raw, help_layout=has_help)!=source:
        raise ValueError('native-list complete replay drift')
    return raw


def instrument_native_list(source, *, help_layout=True):
    import instrument_widescreen_units as wide
    if source.count('#include "units.hpp"\n')!=1 or BATTLE_NUMBER_INCLUDE in source:
        raise ValueError('battle number native-list include boundary drift')
    source=source.replace('#include "units.hpp"\n','#include "units.hpp"\n'+BATTLE_NUMBER_INCLUDE+ACTOR_TEXT_INCLUDE,1)
    label = 'L_001163E4:\n'
    actor_return='L_001163F4:\n    set32(c.r[16], c.r[16].w[0] + 48u);\n'
    if source.count(actor_return)!=1:
        raise ValueError('dialogue actor list return drift')
    source=source.replace(actor_return,actor_return.replace('    set32',ACTOR_LIST_END+'    set32',1),1)
    if source.count(label) != 1:
        raise ValueError('System native UI list seam drift')
    begin,end='L_001147E8:\n','L_00114A28:\n'
    if source.count(begin)!=1 or source.count(end)!=1:
        raise ValueError('System original sprite packet boundary drift')
    validation=wide.portrait_validation_source(source)
    body=validation[validation.index(begin):validation.index(end)]
    if wide.GAUGE_PACKET_CALL in body:
        body=wide.encounter_packet_stage(body,inverse=True)
    # Authenticate the known wide producer but leave its packet stores intact.
    # The observer deliberately reads the resulting actual XYZ, not a second
    # independently guessed widescreen formula.
    if 'ps2::at1_widescreen::session().' in body:
        body=body.replace('.category_panel_xyz(', '.party_panel_xyz(')
        for offset in (48,64):
            old=f'    st64((c.r[13].w[0] + {offset}u), c.r[14].d[0]);\n'
            wrapped=wide.observed_store(old, 'ps2::at1_widescreen::session().panel_xyz(c.r[17].w[0], c.r[14].d[0])')
            scoped=wrapped.replace('panel_xyz(c.r[17]', 'panel_xyz(c, c.r[17]')
            stamped=wide.hud_value_store(old,'party_panel_xyz(c, c.r[17].w[0], c.r[14].d[0])',13,offset)
            # The wide producer may attach a party receipt after the final XYZ.
            # Invert the exact attached pair for authentication, not for output.
            if offset==64:
                body=body.replace(stamped+wide.BATTLE_SPRITE_STORES[0x114a00],stamped,1)
            if sum(body.count(v) for v in (wrapped,scoped,stamped))!=1:raise ValueError('System sprite wide producer drift')
            body=body.replace(wrapped,old,1).replace(scoped,old,1).replace(stamped,old,1)
    if sha(body.encode())!='a5692f1b0b809a0dd764889fb0e979dc41e356ff51f6926f4d03c2d531fd7912':
        raise ValueError('System original sprite packet consumer drift')
    source=source.replace('L_00114A04:\n','L_00114A04:\n'+root_sprite_insertion(),1)
    begin,end='L_00114788:\n','L_001147E8:\n'
    if source.count(begin)!=1 or source.count(end)!=1 or sha(source[source.index(begin):source.index(end)].encode())!='146cabf79bb5e904eaf25f6ee28d7de8ff1bb3ec61d93f8f07c6a3e9f859ad1e':
        raise ValueError('System flipped-arrow wrapper drift')
    source=source.replace('L_001147C8:\n','L_001147C8:\n'+root_arrow_insertion(),1)
    begin,end='L_00114CCC:\n','L_00114F44:\n'
    if source.count(begin)!=1 or source.count(end)!=1:
        raise ValueError('System meter scaled-packet boundary drift')
    body=source[source.index(begin):source.index(end)]
    if 'ps2::at1_widescreen::session().' in body:
        body=body.replace('.category_panel_xyz(', '.party_panel_xyz(')
        for offset in (48,64):
            old=f'    st64((c.r[12].w[0] + {offset}u), c.r[14].d[0]);\n'
            wrapped=wide.observed_store(old, 'ps2::at1_widescreen::session().panel_xyz(c.r[17].w[0], c.r[14].d[0])')
            scoped=wrapped.replace('panel_xyz(c.r[17]', 'panel_xyz(c, c.r[17]')
            stamped=wide.hud_value_store(old,'party_panel_xyz(c, c.r[17].w[0], c.r[14].d[0])',12,offset)
            if offset==64:
                body=body.replace(stamped+wide.BATTLE_SPRITE_STORES[0x114f14],stamped,1)
            if sum(body.count(v) for v in (wrapped,scoped,stamped))!=1:raise ValueError('System meter wide producer drift')
            body=body.replace(wrapped,old,1).replace(scoped,old,1).replace(stamped,old,1)
    if sha(body.encode())!='c9506452bc1bac44adba7670c0fb5cf22f60257d5a4c3f755a2cc0e07ac0ebb6':
        raise ValueError('System meter scaled-packet producer drift')
    source=source.replace('L_00114F18:\n','L_00114F18:\n'+root_meter_insertion(),1)
    source = source.replace(label, label + native_list_insertion(), 1)
    return instrument_help(source) if help_layout else source



def input_source_identity():
    # Preserve explicit spec imports: load only the exact adjacent helper.
    import importlib.util
    spec = importlib.util.spec_from_file_location(
        '_at1_instrument_input_identity', Path(__file__).with_name('instrument_input_identity.py'))
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper

def snapshot(folder, elf, *, profile=None):
    profile = active_profile(profile)
    data = Path(elf).read_bytes()
    image = profile.validate(data)
    system = system_widget_binding(profile, image)
    menu_draw_prefix(profile, image, system)
    system_page_binding(profile, image)
    return {'format': 'at1-ui-unit-input-v2', 'elf_sha256': sha(data),
            'profile_id': profile.name, 'profile_sha256': profile.profile_sha256,
            'files': inventory(folder),
            'source_identity': input_source_identity().capture(Path(__file__).resolve().parents[1], 'ui_text')}


def instrument(folder, output, elf, binding, *, profile=None):
    check_profile_file = profile is None
    profile = active_profile(profile)
    hooks, prompt_hooks = profile.group('ui'), profile.group('prompt')
    copies, metrics = profile.group('copy'), profile.group('metric')
    folder, output = Path(folder), Path(output)
    if output.exists() or output.is_symlink():
        raise ValueError('refusing existing UI output')
    if output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('UI input/output overlap')
    input_source_identity().require_current(binding)
    exact_keys(binding, ('format', 'elf_sha256', 'profile_id', 'profile_sha256', 'files', 'source_identity'),
               'UI generated input binding (regenerate pre-profile snapshots)')
    if binding != snapshot(folder, elf, profile=profile):
        raise ValueError('UI generated source binding drift')
    files = {name: (folder/name).read_bytes() for name in binding['files']}
    if {n: sha(b) for n, b in files.items()} != binding['files']:
        raise ValueError('UI input changed during copy')
    sources = {n: b.decode('utf-8') for n, b in files.items() if n.endswith('.cpp')}
    if any('at1_ui_text::observe' in text or 'at1_ui_text.hpp' in text for text in sources.values()):
        raise ValueError('UI input already instrumented')
    # Pinned existing metric instructions route through the parent adapter. Its
    # source integration must delegate to UI first; no global dispatch hook.
    for pc in metrics:
        marker = f'if (ps2::at1_text::observe(c, 0x{pc:08X}u)) return;'
        if sum(t.count(marker) for t in sources.values()) != 1:
            raise ValueError('UI stage requires existing text-ascii metric hooks')
    for pc, (first, _) in (copies | metrics).items():
        marker = f'    if (ps2::at1_text::observe(c, 0x{pc:08X}u)) return;\n'
        label = f'L_{pc:08X}:\n'
        owners = [text for text in sources.values() if label in text]
        if len(owners) != 1 or owners[0].count(label) != 1 or sum(t.count(marker) for t in sources.values()) != 1:
            raise ValueError('missing/duplicate UI delegated source-copy/metric observer/label')
        after = owners[0].split(label, 1)[1]
        if not after.startswith(marker):
            raise ValueError('UI stage requires existing source-copy/metric observer before original instruction')
        after = after[len(marker):]
        after = re.sub(r'^    probe\(c, 0x'+f'{pc:08X}'+r'u\);\n', '', after, count=1)
        if not after.startswith('    '+first+'\n'):
            raise ValueError('UI delegated copy/metric instruction/form drift')
    targets = {}
    for pc, (first, _) in (hooks | prompt_hooks).items():
        label = f'L_{pc:08X}:\n'
        hits = [name for name, text in sources.items() if re.search('^'+re.escape(label), text, re.M)]
        if len(hits) != 1 or sources[hits[0]].count(label) != 1:
            raise ValueError(f'missing/duplicate UI hook label {pc:08X}')
        name = hits[0]
        if not re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', name):
            raise ValueError('unknown UI hook owner')
        after = sources[name].split(label, 1)[1]
        after = re.sub(r'^    probe\(c, 0x'+f'{pc:08X}'+r'u\);\n', '', after, count=1)
        if not after.startswith('    '+first+'\n'):
            raise ValueError(f'unknown UI hook instruction/form {pc:08X}')
        targets[pc] = name
    transformed = dict(files)
    image = profile.validate(Path(elf).read_bytes())
    system_binding = system_widget_binding(profile, image)
    menu_prefix = menu_draw_prefix(profile, image, system_binding)
    validate_menu_draw(sources['unit_000C.cpp'])
    validate_dialogue_draw(sources, image)
    validate_item_names(sources)
    validate_help(sources, image)
    validate_battle_numbers(sources, image)
    recipe_unit = 'unit_0085.cpp'
    validate_recipe_consumers(sources)
    transformed[recipe_unit] = instrument_recipe_message(sources[recipe_unit], image).encode()
    transformed[CRAFTING_HEADING_UNIT] = instrument_crafting_headings(sources, image).encode()
    transformed.update(instrument_field_pickup(sources, image))
    transformed[ATTACK_CAPTION_UNIT] = instrument_attack_caption(sources[ATTACK_CAPTION_UNIT], image).encode()
    for pc, name in targets.items():
        text = transformed[name].decode('utf-8')
        label = f'L_{pc:08X}:\n'
        ui_call = f'    if (ps2::at1_ui_text::observe(c, 0x{pc:08X}u)) return;\n'
        prompt_call = f'    if (ps2::at1_input_prompts::observe(c, 0x{pc:08X}u)) return;\n'
        if pc in (profile.address('ui.measure.begin'), profile.address('ui.draw.begin')):
            prompt_call = f'    if (ps2::at1_input_prompts::observe(c, 0x{pc:08X}u, ps2::at1_ui_text::prompt_source_identity(c, 0x{pc:08X}u))) return;\n'
            injection = (MENU_DRAW if pc == profile.address('ui.draw.begin') else '') + ui_call + prompt_call
        elif pc in (profile.address('ui.measure.end'), profile.address('ui.draw.end')):
            injection = prompt_call + ui_call
        elif pc in prompt_hooks:
            injection = prompt_call
        else:
            injection = ui_call
        text = text.replace(label, label+injection, 1)
        if '#include "at1_input_prompts.hpp"\n' not in text:
            text = '#include "at1_input_prompts.hpp"\n'+text
        if '#include "at1_ui_text.hpp"\n' not in text:
            text = '#include "at1_ui_text.hpp"\n'+text
        transformed[name] = text.encode('utf-8')
    include = '#include "at1_ui_text.hpp"\n'
    transformed['unit_000C.cpp'] = instrument_dialogue_draw(instrument_text_layout(transformed['unit_000C.cpp'].decode())).replace(
        include, include + menu_prefix, 1).encode()
    # Actual original System draw consumer, independent of RU being enabled.
    system_span = next(s for s in profile.menu_evidence['source_spans'] if s['name'] == 'system_widget_values')
    system_unit = f"unit_{system_span['unit']}.cpp"
    begin, end = int(system_span['begin'], 16), int(system_span['end'], 16)
    label, end_label = f'L_{begin:08X}:\n', f'L_{end:08X}:\n'
    system_source = sources.get(system_unit, '')
    if system_source.count(label) != 1 or system_source.count(end_label) != 1:
        raise ValueError('missing/duplicate System widget preparation AOT body')
    original_body = system_source[system_source.index(label):system_source.index(end_label)]
    system_proof = profile.menu_evidence['system_menu']['native_widget_prepare']
    if sha(original_body.encode()) != system_proof['aot_sha256']:
        raise ValueError('System widget preparation complete AOT body drift')
    if any('at1_system_menu::' in source or 'at1_system_menu.hpp' in source for source in sources.values()):
        raise ValueError('System widget input already instrumented')
    system_call = '    if (ps2::at1_system_menu::prepare(c, at1_system_menu_binding)) return;\n'
    page_binding = system_page_binding(profile, image)
    validate_page_aot(profile, sources)
    transformed[system_unit] = (system_widget_prefix(system_binding) +
        system_page_prefix(page_binding) + instrument_page(
            transformed[system_unit].decode().replace(label, label + system_call, 1), profile)).encode()
    list_unit = 'unit_0005.cpp'
    transformed[list_unit] = ('#include "at1_system_menu.hpp"\n' + system_page_prefix(page_binding) +
        instrument_native_list(transformed[list_unit].decode())).encode()
    # Bind the complete original actor clamp and its return. This separate
    # source observer never replaces the authored result.
    actor_unit='unit_000F.cpp'
    actor=transformed[actor_unit].decode()
    for lo,hi,digest in (
        (0x13f704,0x13f7bc,'95f23db4df01ce37917020a9d101f8ab361f36f4ba76ec4f16d3d834d0ccc824'),
        (0x13fc84,0x13fce8,'21deccaf36754244fa4eabf58ce740754969860c112b4732b607d2d447b1a710'),
    ):
        first,last=f'L_{lo:08X}:\n',f'L_{hi:08X}:\n'
        if actor.count(first)!=1 or actor.count(last)!=1 or sha(
                actor[actor.index(first):actor.index(last)].encode())!=digest:
            raise ValueError('stock dialogue anchor body drift')
    if 'ps2::at1_desktop_pointer::session().finish_balloon' in actor:
        for pc,word in ((0x13f9e4,0x27bdff80),(0x13fcc0,0xafa20020)):
            label=f'L_{pc:08X}:\n'
            if actor.count(label)!=1 or struct.unpack('<I',image.read(pc,4))[0]!=word:
                raise ValueError('dialogue anchor source drift')
            actor=actor.replace(label,label+f'    ps2::at1_text::observe(c, 0x{pc:08X}u);\n',1)
        transformed[actor_unit]=actor.encode()
    # The actor prefix uses the original resumable 1401E0 entry, followed
    # immediately by the original pointer-before-draw observer.
    prefix_unit='unit_0010.cpp'
    prefix_source=transformed[prefix_unit].decode()
    head=('L_001401E0:\n'
          '    if (ps2::at1_text::observe(c, 0x001401E0u)) return;\n')
    if 'ps2::at1_desktop_pointer::session().finish_balloon' in actor:
        table=re.search(r'const std::uint16_t entries_0010\[4096\] = \{(.*?)\n\};',prefix_source,re.S)
        entries=[int(v) for v in re.findall(r'\d+',table.group(1))] if table else []
        if (prefix_source.count(head+'    ps2::at1_desktop_pointer::session().before_draw(')!=1 or
                len(entries)!=4096 or entries[(0x1401e0&0x3fff)>>2]!=34 or
                prefix_source.count('case 34u: goto L_001401E0;')!=1 or image.u32(0x1401e0)!=0x02c0202d):
            raise ValueError('native dialogue prefix entry/return drift')
        prefix="""    if (ps2::at1_text::take_dialogue_prefix(c)) {
        c.r[4].d[0] = c.r[22].d[0];
        c.r[31].d[0] = 0x001401E0u;
        if (depth < kMaxDepth) unit_0001(c, 259u, depth + 1u);
        else { c.pc = 0x0010694Cu; return; }
        if (c.pc != 0x001401E0u) [[unlikely]] return;
        goto L_001401E0;
    }
"""
        transformed[prefix_unit]=prefix_source.replace(head,head+prefix,1).encode()
    project = Path(__file__).resolve().parents[1]
    receipt = {'format': 'at1-ui-unit-output-v1', 'input': binding,
               'instrumenter_sha256': sha(Path(__file__).read_bytes()),
               'source_profile': {'id': profile.name, 'sha256': profile.profile_sha256,
                                  'path': UI_PROFILE_PATH.relative_to(project).as_posix(),
                                  'validator_sha256': sha((project/'tools/game_source_bindings.py').read_bytes())},
               'module_sources': {n: sha((project/n).read_bytes()) for n in
                                  ('native/at1_ui_text.cpp', 'native/at1_ui_text.hpp', 'native/at1_input_prompts.cpp', 'native/at1_input_prompts.hpp',
                                   'native/at1_system_menu.cpp', 'native/at1_system_menu.hpp', 'native/at1_native_ui.hpp', 'native/at1_ui_coordinates.hpp',
                                   'native/at1_window_ui.hpp', 'native/at1_encounter_hud_carry.hpp',
                                   'native/at1_dialogue_scene.hpp', 'native/at1_dialogue_anchor_intent.hpp',
                                   'native/at1_pc_settings_model.hpp', 'native/at1_text_renderer.hpp',
                                   'native/at1_text_layout.hpp', 'native/at1_help_layout.hpp',
                                   'native/at1_battle_numbers_source.hpp')},
               'text_layout': {'unit': 'unit_000C.cpp', 'entry': '00132D70',
                               'continuation': '00132E24', 'aot_sha256': LAYOUT_AOT_SHA},
               'battle_numbers': {'unit': 'unit_0005.cpp', 'entry': '001163E4',
                                  'continuation': '001163F4', 'flush': '0010694C',
                                  'bodies': {f'{u}:{lo:08X}-{hi:08X}': digest
                                             for u, lo, hi, digest in BATTLE_NUMBER_AOT},
                                  'data': {f'{lo:08X}+{size}': digest
                                           for lo, size, digest in BATTLE_NUMBER_DATA}},
               'menu_text': {'binding_sha256': sha(menu_prefix.encode()), 'unit': 'unit_000C.cpp',
                             'entry': '0013233C', 'return': '00117640'},
               'dialogue_text': {'unit': 'unit_000C.cpp', 'entry': '0013233C',
                                 'return': '0013E8C0', 'flush_resume': '001324E0',
                                 'bodies': {f'{u}:{lo:08X}-{hi:08X}': digest
                                            for u, lo, hi, digest in DIALOGUE_AOT}},
               'recipe_message': {'unit': recipe_unit, 'capture': '00314514', 'retire': '00314544',
                                  'consumer': '0013F2E8', 'aot_sha256': RECIPE_MESSAGE_AOT_SHA},
               'crafting_headings': {'unit': CRAFTING_HEADING_UNIT,
                                     'routes': {f'{capture:08X}': f'{retire:08X}'
                                                for _, _, _, capture, _, retire in CRAFTING_HEADINGS}},
               'attack_caption': {'unit': ATTACK_CAPTION_UNIT, 'width': '002B988C',
                                  'bodies': {f'{lo:08X}-{hi:08X}': digest for lo, hi, digest in ATTACK_CAPTION_BODIES}},
               'system_widgets': {'unit': system_unit, 'entry': f'{begin:08X}',
                                  'source_sha256': system_proof['source_sha256'],
                                  'aot_sha256': system_proof['aot_sha256'],
                                  'binding': system_binding,
                                  'binding_sha256': sha(json.dumps(system_binding, sort_keys=True).encode())},
               'system_page': {'binding': page_binding, 'bodies': profile.menu_evidence['system_menu']['pc_page']['bodies'],
                               'binding_sha256': sha(json.dumps(page_binding, sort_keys=True).encode())},
               'hooks': {f'{pc:08X}': n for pc, n in sorted(targets.items()) if pc in hooks},
               'prompt_hooks': {f'{pc:08X}': n for pc, n in sorted(targets.items()) if pc in prompt_hooks},
               'delegated_metrics': [f'{pc:08X}' for pc in metrics],
               'delegated_copies': [f'{pc:08X}' for pc in copies],
               'files': {n: sha(b) for n, b in transformed.items()}}
    if check_profile_file and load_profile().profile_sha256 != profile.profile_sha256:
        raise ValueError('UI source profile changed during instrumentation')
    output.parent.mkdir(parents=True, exist_ok=True)
    output.mkdir()
    try:
        for n, b in transformed.items():
            with (output/n).open('xb') as f:
                f.write(b)
        (output/'at1-ui-instrumentation.json').write_text(json.dumps(receipt, indent=2)+'\n')
    except BaseException:
        shutil.rmtree(output)
        raise
    return receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('operation', choices=('snapshot', 'apply'))
    parser.add_argument('--input', type=Path, required=True)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--binding', type=Path, required=True)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    if args.operation == 'snapshot':
        if args.binding.exists():
            parser.error('refusing existing UI input snapshot')
        with args.binding.open('x') as f:
            json.dump(snapshot(args.input, args.elf), f, indent=2)
        print('UI input snapshot created')
    else:
        if args.output is None:
            parser.error('apply requires output')
        receipt = instrument(args.input, args.output, args.elf, load_json(args.binding, 4 << 20))
        print(json.dumps({'hooks': receipt['hooks'], 'delegated_metrics': receipt['delegated_metrics']}))


if __name__ == '__main__':
    main()


