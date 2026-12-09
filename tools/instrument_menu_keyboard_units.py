#!/usr/bin/env python3
"""Source-bound equipment/status/Save-slot keyboard ownership, after desktop/optional recipe hooks.

No pad writes, substituted results, native calls or pointer geometry. The exact
framework enter/return seams identify nested modal ownership. The Press Start
callback gives an accepted input priority over its idle loop. Writes only a
fresh private AOT directory.
"""
from __future__ import annotations
import argparse
import json
from pathlib import Path
import re
import struct
from instrument_fastboot_units import plain_path
from aot_stage import AotStage, file_hashes, sha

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
def keyboard_sites():
    manifest = Path(__file__).resolve().parents[1] / 'native/at1_menu_keyboard_sites.inc'
    sites = {name: [] for name in UNIT_SHA256}
    # These caller and Press Start branch instructions are authenticated without installing hooks.
    words = {
        0x2d3884: 0x31ef2008,
        0x2d389c: 0xa60f0000,
        0x2d3908: 0x29ef0708,
        0x2d390c: 0x15e00008,
        0x2d3910: 0x2402ffff,
        0x2d391c: 0xa6000000,
        0x2e4bd4: 0x27bdfff0,
        0x2e4bf4: 0x0c0b7522,
    }
    entry = re.compile(r'AT1_MENU_SITE\(0x([0-9A-F]{4}), (0x[0-9a-f]+), (0x[0-9a-f]+), \w+\)')
    for row in manifest.read_text(encoding='ascii').splitlines():
        if not row or row.startswith('//'):
            continue
        match = entry.fullmatch(row)
        if not match:
            raise ValueError(f'invalid keyboard hook row: {row}')
        unit, pc, word = match.groups()
        address = int(pc, 16)
        if address in words:
            raise ValueError(f'duplicate keyboard hook PC: {pc}')
        sites[f'unit_{unit}.cpp'].append(address)
        words[address] = int(word, 16)
    return {name: tuple(pcs) for name, pcs in sites.items()}, words


SITES, WORDS = keyboard_sites()
INCLUDE = '#include "at1_desktop_pointer.hpp"\n'
RECEIPT = 'at1-menu-keyboard-instrumentation.json'


def original_unit(name, current):
    """Invert/replay only known upstream transforms, then pin the whole unit."""
    import instrument_pointer_units as pointer
    import instrument_recipe_pointer_units as recipe
    if name == 'unit_000F.cpp':
        raw = pointer.dialogue_original(name, current)
    elif name in ('unit_0077.cpp', 'unit_0070.cpp', 'unit_0071.cpp', 'unit_0084.cpp') and current.startswith(INCLUDE):
        raw = recipe.recipe_original(name, current)
    else:
        raw = current
    if sha(raw.encode()) != UNIT_SHA256.get(name):
        raise ValueError('complete menu keyboard source drift: ' + name)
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
        call = f'    ps2::at1_desktop_pointer::session().menu_keyboard_observe(c, 0x{pc:08X}u);\n'
        text = text.replace(anchor, anchor+call, 1)
    return text if text.startswith(INCLUDE) else INCLUDE+text


def bind_backdrop_sources(source):
    """The authenticated shared author publishes native images at its original calls."""
    ns = 'ps2::at1_backdrop_source'
    for pc, call in ((0x1345d8, 'publish_surface(c)'),
                     (0x1346f4, 'publish_band(c,c.r[19].w[0],true)'),
                     (0x134754, 'publish_band(c,c.r[19].w[0],false)'),
                     (0x134854, 'publish_band(c,c.r[16].w[0],false)')):
        pattern = (rf'(c\.r\[31\]\.sd\[0\] = static_cast<std::int32_t>\(0x{pc:08X}u\); [^;]+;  )'
                   rf'if \(depth < kMaxDepth\) unit_000D\(c, 131u, depth \+ 1u\); '
                   rf'else \{{ c\.pc = 0x001351ACu; return; \}}')
        source, count = re.subn(pattern, lambda m: m[1]+f'{ns}::{call}; c.pc=0x{pc:08X}u;', source)
        if count != 1:
            raise ValueError(f'native backdrop source call drift at {pc:#x}')
    return '#include "at1_backdrop_source.hpp"\n'+source


def retire_backdrop_transfers(files):
    """All users now publish images; remove their unused IMAGE chain authors."""
    def region(text, first, last):
        return text[text.index(f'L_{first:08X}:\n'):text.index(f'L_{last:08X}:\n')]

    constructor = files['unit_000C.cpp'].decode()
    bound = region(constructor, 0x133bf8, 0x133e94)
    if sha(bound.encode()) != '0017f2054d9c6e0b8865af66ec42e05ad40540cc38bac76963cb9519538510de':
        raise ValueError('native backdrop constructor source drift')
    caller = ('    { c.r[31].sd[0] = static_cast<std::int32_t>(0x00133C48u);  '
              'if (depth < kMaxDepth) unit_000C(c, 331u, depth + 1u); '
              'else { c.pc = 0x00133D20u; return; } if (c.pc != 0x00133C48u) [[unlikely]] return; }\n')
    if constructor.count(caller) != 1:
        raise ValueError('native backdrop constructor caller drift')
    constructor = constructor.replace(caller,
        '    ps2::at1_backdrop_source::require_source();\n'
        '    c.r[31].sd[0]=0x00133C48; c.pc=0x00133C48;\n', 1)

    def retire(text, first, last):
        old = region(text, first, last)
        # Dispatch tables still name source PCs. A stale continuation is an
        # explicit error, never a second implementation or a successful no-op.
        labels = re.findall(r'^L_[0-9A-F]+:\n', old, re.M)
        replacement = ''.join(labels) + '    throw std::runtime_error("retired IMAGE transfer continuation");\n'
        return text.replace(old, replacement, 1)

    constructor = retire(constructor, 0x133d20, 0x133e94)
    files['unit_000C.cpp'] = ('#include "at1_backdrop_source.hpp"\n'+constructor).encode()
    transfers = files['unit_000D.cpp'].decode()
    if sha(region(transfers, 0x134d30, 0x13520c).encode()) != 'f191063891f27f87ac362a30e56b3b1755a97a23f8b1ce810759831936dbc256':
        raise ValueError('native IMAGE helpers source drift')
    files['unit_000D.cpp'] = retire(transfers, 0x134d30, 0x13520c).encode()


def instrument(folder, output, elf):
    stage = AotStage(folder, output, RECEIPT)
    data = plain_path(elf).read_bytes()
    if len(data) != 9974324 or sha(data) != ELF_SHA256:
        raise ValueError('unsupported actual ELF')
    for pc, word in WORDS.items():
        if struct.unpack_from('<I', data, pc-0xff000)[0] != word:
            raise ValueError('native menu opcode drift')
    files = stage.inputs
    result = dict(files)
    for name in UNIT_SHA256:
        result[name] = transform_unit(name, files[name].decode()).encode()
    result['unit_000D.cpp'] = bind_backdrop_sources(result['unit_000D.cpp'].decode()).encode()
    retire_backdrop_transfers(result)
    from instrument_native_capture_units import instrument_unit as native_capture
    result['unit_000D.cpp'] = native_capture(result['unit_000D.cpp'].decode(), data).encode()
    project=Path(__file__).resolve().parents[1]
    from instrument_pointer_units import DESKTOP_SOURCES
    before = file_hashes(files)
    receipt = {'adapter_sources': {n: sha((project/n).read_bytes()) for n in DESKTOP_SOURCES}, 'format': 'at1-menu-keyboard-v1', 'elf_sha256': ELF_SHA256,
               'instrumenter_sha256': sha(Path(__file__).read_bytes()),
               'input': before,
               'output': stage.output_hashes(result, before),
               'desktop_modal': True, 'keyboard_only': True, 'native_actions_replaced': False}
    return stage.publish(result, receipt)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('input', 'output', 'elf'):
        parser.add_argument('--'+name, required=True, type=Path)
    args = parser.parse_args()
    print(json.dumps(instrument(args.input, args.output, args.elf), indent=2))


if __name__ == '__main__':
    main()


