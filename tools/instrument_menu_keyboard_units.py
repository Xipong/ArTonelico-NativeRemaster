#!/usr/bin/env python3
"""Source-bound equipment/status/Save-slot keyboard ownership, after desktop/optional recipe hooks.

No pad writes, substituted results, native calls or pointer geometry. The exact
framework enter/return seams identify nested modal ownership. The Press Start
callback gives an accepted input priority over its idle loop. Writes only a
fresh private AOT directory.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
from instrument_fastboot_units import plain_path, read_inputs

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
UNIT_SHA256 = {
    'unit_000D.cpp':'014759f42a844b1411b339f67d662afd51b8edc9cee649ff7a67ae793d24497e',
    'unit_0075.cpp':'864668269284fe1ff103b2bfacbf6dcb7b8511442f4fd1400062add87e5547a6',
    'unit_0074.cpp': '6cf57055e9119af872152248504048c804aceef1751639967303c62beab678ab',
    'unit_0073.cpp': '04679c3553a307ad9f944d3476edbcb8d9eeca2ee2d32fc9ce280ad01e878cba',
    'unit_0072.cpp': '02876c302ea9d7eab3e5a9da0d24a49fbd7cf81db0bc4ab44940ca6b6dba3518',
    'unit_0076.cpp': 'e6fcd509a0452f2a97b1c2d73704d08e1588a2e245c1b7fbf98180b276c4eea4',
    'unit_0077.cpp': 'd70673137ea00cf15e4cd9c39f582ccc75d0916e9723a26d8c92912cae5d8288',
    'unit_0071.cpp': 'e44718855b43b5f703abe928de40c7d11d95526c46ced1ff2f830dcaa1a5e3c5',
    'unit_0070.cpp': '5b0757d83695d3e2e153e7cba4c7d0f91f3e67c9a3c9aa90ceec57112c8725ba',
    'unit_000F.cpp': '1906c1a609a5072574c26a225e2b30d93f13a4026809f4ebe65bd25c52229e85',
    'unit_0083.cpp': '803b0f137bedad1e3a05b8967427118d00665988b1a9e0416d21f4460138cd77',
    'unit_0084.cpp': '827ad183af5e7ec78077bc62fc42d122dca4fae7f8ec827048f793c88b0b179f',
}
SITES = {
    'unit_000D.cpp':(0x1345e8,0x1348a4),
    'unit_0075.cpp':(0x2d5984,0x2d5a60,0x2d5a74,0x2d4928,0x2d4b60,0x2d5044,0x2d5658,0x2d56ac,0x2d685c,0x2d68c0,0x2d68d4,0x2d663c,0x2d66a0,0x2d75f4,0x2d7658,0x2d7674,0x2d7414,0x2d7340,0x2d73cc,0x2d73d0,0x2d7034,0x2d7098,0x2d70ac,0x2d6f00,0x2d6d64,0x2d6db0,0x2d6f30,0x2d7018,0x2d6bdc,0x2d6c40,0x2d6c54,0x2d6b44,0x2d699c,0x2d69f0,0x2d438c,0x2d43e8,0x2d43fc,0x2d42b4,0x2d4378,0x2d4168,0x2d41b4),
    'unit_0074.cpp': (0x2d3db0,0x2d3e54,0x2d3e60,0x2d3c18,0x2d3d9c,0x2d3504,0x2d358c),
    'unit_0073.cpp': (0x2cd268,0x2cd280,0x2cd2fc,0x2cd308,0x2ccc08,0x2ccdfc),
    'unit_0072.cpp': (0x2cada8,0x2cad84,0x2cadc0,0x2ca7ec,0x2ca870,0x2c8aa0,0x2c8b00,0x2c8b74,0x2c82d8,0x2c8380),
    'unit_0071.cpp': (0x2c6c6c,0x2c6cbc,0x2c6d48,0x2c6500,0x2c65ac),
    'unit_0076.cpp': (0x2dbba8, 0x2dbd68),
    'unit_0077.cpp': (0x2dd488, 0x2dd4f8, 0x2dd6c0),
    'unit_0070.cpp': (0x2c3d34, 0x2c3d98, 0x2c3e24, 0x2c2784, 0x2c2a5c),
    'unit_000F.cpp': (0x13cc38, 0x13cd68),
    'unit_0083.cpp': (0x30dafc, 0x30dc90, 0x30c3e0, 0x30c4d4, 0x30c4e8, 0x30c0f0, 0x30c314, 0x30c334, 0x30c34c, 0x30c578),
    'unit_0084.cpp': (0x312400,0x31246c,0x312480,0x310a8c,0x310bb0,0x310588, 0x3105ec, 0x310604),
}
WORDS = {0x2d5984:0x27bde400,0x2d5a60:0x3a0202d,0x2d5a74:0xdfbf1bf0,0x2d4928:0x27bdffc0,0x2d4b60:0xdfb00010,0x2d5044:0x862e0e06,0x2d5658:0xdfb00000,0x2d56ac:0xdfb00000,0x2d685c:0x27bd92f0,0x2d68c0:0x3a0202d,0x2d68d4:0xdfbf6d00,0x2d663c:0x27bdffe0,0x2d66a0:0xdfb00000,0x2d75f4:0x27bdefc0,0x2d7658:0x8faf102c,0x2d7674:0xdfbf1030,0x2d7414:0xdfb00000,0x2d7340:0x27bdffe0,0x2d73cc:0xdfb00000,0x2d73d0:0xdfb10008,0x1345e8:0x27bdffb0,0x1348a4:0xdfb10008,0x2d7034:0x27bdf060,0x2d7098:0x3a0202d,0x2d70ac:0xdfbf0f90,0x2d6f00:0xdfb00000,0x2d6d64:0x27bdffe0,0x2d6db0:0xdfb00000,0x2d6f30:0x240f0002,0x2d7018:0x1c0102d,0x2d6bdc:0x27bded60,0x2d6c40:0x3a0202d,0x2d6c54:0xdfbf1290,0x2d6b44:0xdfb00000,0x2d699c:0x27bdffe0,0x2d69f0:0xdfb00000,0x2d438c:0x27bdf5d0,0x2d43e8:0x3a0202d,0x2d43fc:0xdfbf0a20,0x2d42b4:0x240f0002,0x2d4378:0x1c0102d,0x2d4168:0x27bdffe0,0x2d41b4:0xdfb00000,0x2d3db0:0x27bdf660,0x2d3e54:0x3a0202d,0x2d3e60:0xc04f36e,0x2d3c18:0x240f0001,0x2d3d9c:0xdfb00000,0x2d3504:0x27bdffe0,0x2d358c:0x8e0f0970,0x312400:0x3c0c0002,0x31246c:0x03a0202d,0x312480:0x3c0c0002,0x310a8c:0x27bdffe0,0x310bb0:0xdfb00000,0x2cd268:0x27bdfff0,0x2cd280:0x0040802d,0x2cd2fc:0x0200202d,0x2cd308:0x0c0400f0,0x2ccc08:0x27bdffe0,0x2ccdfc:0xdfb00000,0x2cada8:0x27bdc360,0x2cad84:0x0200202d,0x2cadc0:0xdfbf3c90,0x2ca7ec:0x27bdffe0,0x2ca870:0xdfb00000,0x2c8aa0:0x3c0c0001,0x2c8b00:0x03a0202d,0x2c8b74:0x3c0c0001,0x2c82d8:0x27bdffe0,0x2c8380:0xdfb00000, 0x2c6c6c:0x27bd8040,0x2c6cbc:0x03a0202d,0x2c6d48:0xdfbf7fb0,0x2c6500:0x27bdffe0,0x2c65ac:0xdfb00000, 0x30c3e0: 0x27bdffe0, 0x30c4d4: 0xdfb00000, 0x2dd488: 0x3c0c0001, 0x2dd4f8: 0x0c06616a, 0x2dd6c0: 0x3c0c0001,
         0x2dbba8: 0x27bdffe0, 0x2dbd68: 0xdfb10008, 0x2e4bd4: 0x27bdfff0, 0x2e4bf4: 0x0c0b7522,0x30c4e8: 0x27bdfff0, 0x30c0f0: 0x8f8fafc0, 0x30c314: 0x0c0c2fec,
         0x30c334: 0x0c041ad4, 0x30c34c: 0x0c042162, 0x30c578: 0xdfb00000,0x2c3d34: 0x3c0c0001, 0x2c3d98: 0x03a0202d, 0x2c3e24: 0x3c0c0001,
         0x2c2784: 0x27bdffc0, 0x2c2a5c: 0xdfb00000,0x310588: 0x3c0c0001, 0x3105ec: 0x3c0f0001,
         0x310604: 0x3c0c0001, 0x13cc38: 0x27bdffd0,
         0x13cd68: 0x25efffff, 0x30dafc: 0x27bdffe0,
         0x30dc90: 0xdfb00000,
         0x2d3884: 0x31ef2008, 0x2d389c: 0xa60f0000,  # Circle/Start mask and accepted stage store
         0x2d3908: 0x29ef0708, 0x2d390c: 0x15e00008, 0x2d3910: 0x2402ffff, 0x2d391c: 0xa6000000}
INCLUDE = '#include "at1_desktop_pointer.hpp"\n'
RECEIPT = 'at1-menu-keyboard-instrumentation.json'


def sha(data):
    return hashlib.sha256(data).hexdigest()


def original_unit(name, current):
    """Invert/replay only known upstream transforms, then pin the whole unit."""
    import instrument_dialogue_pointer_units as dialogue
    import instrument_pointer_units as pointer
    import instrument_recipe_pointer_units as recipe
    if name == 'unit_000F.cpp':
        upstream = current.replace(pointer.DESKTOP_INCLUDE, dialogue.INCLUDE, 1).replace(pointer.DESKTOP_SESSION, dialogue.NAMESPACE)
        raw = upstream.removeprefix(dialogue.INCLUDE)
        raw = raw.replace(f'    set32(c.r[15], {dialogue.NAMESPACE}.pressed_read(c, {pointer.RAM}, ld32((c.r[15].w[0] - 5584u))));\n', dialogue.READ)
        raw = re.sub(r'^    '+re.escape(dialogue.NAMESPACE)+r'\.(?:before_draw|after_draw|finish_balloon|native_lifetime)\([^;\n]+\);\n', '', raw, flags=re.M)
        raw = re.sub(re.escape(dialogue.NAMESPACE)+r'\.native_lifetime\([^;]+; ', '', raw)
        expected = dialogue.transform_unit(name, raw).replace(dialogue.INCLUDE, pointer.DESKTOP_INCLUDE, 1).replace(dialogue.NAMESPACE, pointer.DESKTOP_SESSION)
    elif name == 'unit_0077.cpp' and current.startswith(INCLUDE):
        raw=current[len(INCLUDE):]
        for pc in recipe.SHOP_SITES[name]:
            hook=f'    ps2::at1_desktop_pointer::session().shop_observe(c, 0x{pc:x}u, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n'
            anchor=f'L_{pc:08X}:\n'+hook
            if raw.count(anchor)!=1:raise ValueError('exact Shop/menu source composition drift')
            raw=raw.replace(anchor,f'L_{pc:08X}:\n',1)
        expected=recipe.transform_unit(name,raw,desktop_modal=True)
    elif name == 'unit_0070.cpp'  and current.startswith(INCLUDE):
        raw = current[len(INCLUDE):]
        for pc in recipe.TARGET_SITES[name]:
            hook = f'    ps2::at1_desktop_pointer::session().items_target_observe(c, 0x{pc:x}u, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n'
            anchor = f'L_{pc:08X}:\n'+hook
            if raw.count(anchor) != 1:
                raise ValueError('exact target/menu source composition drift')
            raw = raw.replace(anchor, f'L_{pc:08X}:\n', 1)
        expected = recipe.transform_unit(name, raw, desktop_modal=True)
    elif name == 'unit_0071.cpp' and current.startswith(INCLUDE):
        raw = current[len(INCLUDE):]
        raw = re.sub(r'^    ps2::at1_desktop_pointer::session\(\)\.items_observe\(c, 0x[0-9a-f]+u, std::span<const std::uint8_t>\(ps2::PS2_RAM, ps2::kRamSize\)\);\n', '', raw, flags=re.M)
        expected = recipe.transform_unit(name, raw, desktop_modal=True)
    elif name == 'unit_0084.cpp' and current.startswith(INCLUDE):
        raw = current[len(INCLUDE):]
        for pc, seam in recipe.SITES[name]:
            call = f'    ps2::at1_desktop_pointer::session().recipe_observe(c, ps2::at1_recipe_pointer::Seam::{seam}, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n'
            anchor = f'L_{pc:08X}:\n'+call
            if raw.count(anchor) != 1:
                raise ValueError('exact recipe observer drift')
            raw = raw.replace(anchor, f'L_{pc:08X}:\n', 1)
        expected = recipe.transform_unit(name, raw, desktop_modal=True)
    else:
        raw = expected = current
    if name not in UNIT_SHA256 or sha(raw.encode()) != UNIT_SHA256[name] or expected != current:
        raise ValueError('complete menu keyboard source drift: '+name)
    return raw


def transform_unit(name, text):
    original_unit(name, text)
    if name == 'unit_0074.cpp':
        # 2D389C has already selected stage 2 on Circle/Start. Do not let
        # the same callback start the idle fade and overwrite it with stage 0.
        # Keep both motion updates and the branch's original return delay slot.
        branch = ('    { const bool t = c.r[15].d[0] != 0ull; set32(c.r[2], 0u - 1u);'
                  '  if (t) { goto L_002D3930; } }\n')
        if text.count(branch) != 1:
            raise ValueError('missing/duplicate Press Start idle branch')
        text = text.replace(branch, branch.replace('!= 0ull;', '!= 0ull || ld16(c.r[16].w[0]) == 2u;'), 1)
    for pc in SITES[name]:
        anchor = f'L_{pc:08X}:\n'
        if text.count(anchor) != 1:
            raise ValueError('missing/duplicate native menu keyboard seam')
        call = f'    ps2::at1_desktop_pointer::session().menu_keyboard_observe(c, 0x{pc:08X}u, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n'
        text = text.replace(anchor, anchor+call, 1)
    return text if text.startswith(INCLUDE) else INCLUDE+text


def bind_title_backdrop(source):
    """Called only after the complete original 000D unit was authenticated.

    Keep the first iteration's original upload/author/submit calls. The
    render owner decides on their exact ordered GIF bytes before the backedge;
    refusal replays them untouched and the original loop continues.
    """
    ns = 'ps2::gs::at1_title_backdrop'
    anchors = ('001346DC', '00134840')
    for label, index, transition in zip(anchors, (19, 16), ('true', 'false')):
        anchor = f'L_{label}:\n'
        if source.count(anchor) != 1:
            raise ValueError('missing native title loop head')
        # The prologue has latched the packet owner in s2 on both paths.
        source = source.replace(anchor, anchor +
            f'    if (!c.r[{index}].w[0]) {ns}::arm(c, c.r[18].w[0], {transition});\n', 1)

    direct = 'L_001345B4:\n'
    if source.count(direct) != 1:
        raise ValueError('missing neutral title transfer continuation')
    source = source.replace(direct, direct +
        f'    {ns}::arm(c, c.r[16].w[0], false, true);\n', 1)
    direct_end = 'L_001345D8:\n'
    if source.count(direct_end) != 1:
        raise ValueError('missing neutral title transfer end')
    source = source.replace(direct_end, direct_end + f'    {ns}::finish(c);\n', 1)
    for label in ('001346D4', '00134838'):
        pattern = r'(if \(c\.r\[15\]\.d\[0\] != 0ull)(\) \{[^\n]+goto L_' + label + r'; \})'
        source, n = re.subn(pattern, rf'\1 && !{ns}::finish(c)\2', source)
        if n != 1:
            raise ValueError('missing native title backedge')
    anchor = 'L_001348A4:\n'
    if source.count(anchor) != 1:
        raise ValueError('missing native title epilogue')
    return ('#include "at1_title_backdrop.hpp"\n' +
            source.replace(anchor, anchor + f'    {ns}::end(c);\n', 1))


def bind_whole_backdrop(source):
    """Observe the complete shared 1345E8 single-layer strip branch, never skip it."""
    ns = 'ps2::gs::at1_title_backdrop'
    head, epilogue = 'L_00134840:\n', 'L_001348A4:\n'
    start, stop = 'L_00134838:\n', epilogue
    if any(source.count(anchor) != 1 for anchor in (start, head, stop)):
        raise ValueError('missing/duplicate CT24 backdrop producer seam')
    i, j = source.index(start), source.index(stop)
    body = source[i:j]
    body = body.replace(head, head + f'    if (!c.r[16].w[0]) {ns}::arm_strips(c, c.r[18].w[0]);\n', 1)
    upload = ('c.r[31].sd[0] = static_cast<std::int32_t>(0x00134854u); set32(c.r[4], c.r[4].w[0] + c.r[19].w[0]);  '
              'if (depth < kMaxDepth) unit_000D(c, 131u, depth + 1u);')
    if body.count(upload) != 1:
        raise ValueError('CT24 SDK upload call drift')
    body = body.replace(upload, upload.replace('unit_000D(c, 131u, depth + 1u);',
        f'{{ {ns}::StripDmaScope source(c, c.r[4].w[0], c.r[16].w[0]); unit_000D(c, 131u, depth + 1u); }}'), 1)
    for pc in (0x134840, 0x134854, 0x13485c, 0x134888, 0x134890):
        guard = f'if (c.pc != 0x{pc:08X}u) [[unlikely]] return;'
        if body.count(guard) != 1:
            raise ValueError('missing CT24 backdrop exit')
        body = body.replace(guard, guard.replace('return;', f'{{ {ns}::end_strips(c, false); return; }}'), 1)
    safe_point = 'if (c.budget < 0 && preempt(c)) {'
    if body.count(safe_point) != 1:
        raise ValueError('missing CT24 backdrop preemption point')
    body = body.replace(safe_point, safe_point + f' {ns}::end_strips(c, false);', 1)
    return source[:i] + body + epilogue + f'    {ns}::end_strips(c, true);\n' + source[j+len(epilogue):]


def bind_new_game_pair(source):
    """After complete unit auth; observe only the two-layer producer's lifetime."""
    ns = 'ps2::gs::at1_new_game_transition'
    loop, head, tail = 'L_001346D4:\n', 'L_001346DC:\n', 'L_001347B4:\n'
    if any(source.count(seam) != 1 for seam in (loop, head, tail)):
        raise ValueError('missing/duplicate two-layer New Game seam')
    i, j = source.index(loop), source.index(tail)
    if not i < source.index(head) < j:
        raise ValueError('two-layer New Game seam order drift')
    body = source[i:j]
    cancel = f'{ns}::observe_pair(c, {ns}::PairSeam::cancel);'
    # A wrong continuation includes AOT depth exits and nested callee
    # unwinds. A successful ordinary budget refill is not a cancellation.
    body, depth = re.subn(r'(else \{ c\.pc = 0x[0-9A-F]{8}u; )return;', r'\1'+cancel+' return;', body)
    body, returns = re.subn(r'(if \(c\.pc != 0x[0-9A-F]{8}u\) \[\[unlikely\]\] )return;', r'\1{ '+cancel+' return; }', body)
    old_unwind = 'if (c.pc != 0x00134724u) [[unlikely]] { ' + cancel
    if body.count(old_unwind) != 1:
        raise ValueError('missing first old-band author unwind')
    body = body.replace(old_unwind, old_unwind.replace('PairSeam::cancel', 'PairSeam::first_author_unwind'), 1)
    safe_point = 'if (c.budget < 0 && preempt(c)) { c.pc = 0x001346D4u | kUnwind;'
    if depth != 11 or returns != 11 or body.count(safe_point) != 1:
        raise ValueError('two-layer New Game unwind drift')
    body = body.replace(safe_point, safe_point + ' ' + cancel, 1)
    body = body.replace(head, head + f'    if (!c.r[19].w[0]) {ns}::observe_pair(c, {ns}::PairSeam::begin);\n', 1)
    # The ordinary returns from 111844 are also real dispatch entries:
    # 10D928 can yield before the first draw packet exists. Observe only
    # after packet authoring, before the unmodified 10694C scratch send.
    for pc, layer in ((0x134724, 'old'), (0x134788, 'current')):
        seam = f'L_{pc:08X}:\n'
        if body.count(seam) != 1 or not re.search(rf'^    case \d+u: goto L_{pc:08X};$', source, re.M):
            raise ValueError('missing two-layer New Game packet continuation')
        body = body.replace(seam, seam + f'    {ns}::observe_pair_packet(c, {ns}::PairLayer::{layer});\n', 1)
    # Match the two real chain calls after the original delay-slot operand
    # has produced a concrete A0. A depth unwind must not arm a transfer.
    for pc, layer in ((0x1346f4, 'old'), (0x134754, 'current')):
        call = 'if (depth < kMaxDepth) unit_000D(c, 131u, depth + 1u);'
        anchor = rf'(c\.r\[31\]\.sd\[0\] = static_cast<std::int32_t>\(0x{pc:08X}u\); [^;]+;  ){re.escape(call)}'
        body, n = re.subn(anchor, lambda m: m[1] + 'if (depth < kMaxDepth) { '
                          f'{ns}::observe_pair_image(c, {ns}::PairLayer::{layer}); '
                          'unit_000D(c, 131u, depth + 1u); }', body)
        if n != 1:
            raise ValueError('missing/duplicate two-layer New Game IMAGE chain call')
    return (source[:i] + body +
            tail + f'    {ns}::observe_pair(c, {ns}::PairSeam::returned);\n' + source[j+len(tail):])


def bind_old_band_dma(source):
    # Authenticated SDK normal-mode GIF send. Notify immediately before STR;
    # no guest code or scheduler checkpoint can insert a second sender here.
    tail = ('    c.r[2].d[0] = c.r[2].d[0] | 257ull;\n'
            '    c.r[18].d[0] = ld64((c.r[29].w[0] + 32u));\n'
            '    st32((c.r[16].w[0]), c.r[2].w[0]);\n')
    a, b = source.index('L_0033F884:\n'), source.index('L_0033F8B8:\n')
    body = source[a:b]
    if body.count(tail) != 1:
        raise ValueError('missing/duplicate first-band GIF STR seam')
    body = body.replace(tail, tail.replace('    st32', '    ps2::gs::at1_new_game_transition::old_band_dma_start(c);\n    st32'), 1)
    return source[:a] + body + source[b:]


def bind_new_game_transition(name, source):
    # Bind only the forward VIF1 setup STR. Reverse DMA, polling, and all
    # guest instructions stay under the original owner.
    if name == 'unit_008F.cpp':
        if sha(source.encode()) != '52d759c7dbeb77d99a95ad003109abb681addca819c889e8a5f6b2cea12a9c53':
            raise ValueError('New Game capture setup source drift')
        store = '    st32((c.r[2].w[0]), c.r[4].w[0]);\n'
        anchor = ('L_0033E774:\n'
                  '    st32((c.r[3].w[0]), c.r[2].w[0]);\n'
                  '    c.r[2].sd[0] = static_cast<std::int32_t>(0x10000000u);\n'
                  '    set32(c.r[4], 0u + 257u);\n'
                  '    c.r[2].d[0] = c.r[2].d[0] | 36864ull;\n')
        if source.count(anchor + store) != 1:
            raise ValueError('missing/duplicate New Game capture setup')
        scope = ('    { const auto source = ps2::gs::at1_new_game_transition::capture_setup(c, {ps2::PS2_RAM, ps2::kRamSize});\n'
                 '      ' + store.strip() + ' }\n')
        source = source.replace(anchor + store, anchor + scope, 1)
        return '#include "at1_new_game_transition.hpp"\n' + source

    # After the full-unit pins. The original calls and separate fade at
    # 2CDD38 keep their authored order and continuation.
    if name == 'unit_000D.cpp':
        source = bind_new_game_pair(source)
    sites = {'unit_0073.cpp': ((0x2cdcf8, 'freeze'), (0x2cdd60, 'end')),
             'unit_000D.cpp': ((0x1345b4, 'arm'), (0x1345d8, 'finish'))}
    for pc, action in sites[name]:
        anchor = f'L_{pc:08X}:\n'
        if source.count(anchor) != 1:
            raise ValueError('missing/duplicate New Game transition seam')
        source = source.replace(anchor, anchor + f'    ps2::gs::at1_new_game_transition::{action}(c);\n', 1)
    return '#include "at1_new_game_transition.hpp"\n' + source


def instrument(folder, output, elf):
    folder, output = plain_path(folder), plain_path(output)
    if output.exists() or output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('fresh non-overlapping output required')
    data = plain_path(elf).read_bytes()
    if len(data) != 9974324 or sha(data) != ELF_SHA256:
        raise ValueError('unsupported actual ELF')
    for pc, word in WORDS.items():
        if struct.unpack_from('<I', data, pc-0xff000)[0] != word:
            raise ValueError('native menu opcode drift')
    files = read_inputs(folder)
    if RECEIPT in files:
        raise ValueError('already menu-keyboard instrumented')
    result = dict(files)
    for name in UNIT_SHA256:
        result[name] = transform_unit(name, files[name].decode()).encode()
    result['unit_000D.cpp'] = bind_whole_backdrop(bind_title_backdrop(result['unit_000D.cpp'].decode())).encode()
    for name in ('unit_0073.cpp', 'unit_000D.cpp', 'unit_008F.cpp'):
        result[name] = bind_new_game_transition(name, result[name].decode()).encode()
    # The SDK source pin above covers the separate, disjoint normal-mode GIF STR.
    result['unit_008F.cpp'] = bind_old_band_dma(result['unit_008F.cpp'].decode()).encode()
    project=Path(__file__).resolve().parents[1]
    from instrument_pointer_units import DESKTOP_SOURCES
    receipt = {'adapter_sources': {n: sha((project/n).read_bytes()) for n in DESKTOP_SOURCES}, 'format': 'at1-menu-keyboard-v1', 'elf_sha256': ELF_SHA256,
               'instrumenter_sha256': sha(Path(__file__).read_bytes()),
               'input': {n: sha(b) for n, b in files.items()},
               'output': {n: sha(b) for n, b in result.items()},
               'desktop_modal': True, 'keyboard_only': True, 'native_actions_replaced': False}
    output.mkdir(parents=True)
    for name, content in result.items():
        (output/name).write_bytes(content)
    (output/RECEIPT).write_text(json.dumps(receipt, indent=2)+'\n')
    return receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('input', 'output', 'elf'):
        parser.add_argument('--'+name, required=True, type=Path)
    args = parser.parse_args()
    print(json.dumps(instrument(args.input, args.output, args.elf), indent=2))


if __name__ == '__main__':
    main()


