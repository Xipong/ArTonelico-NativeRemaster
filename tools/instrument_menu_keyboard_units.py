#!/usr/bin/env python3
"""Source-bound equipment/status/Save-slot keyboard ownership, after desktop/optional recipe hooks.

No pad writes, substituted results, native calls or pointer geometry. The exact
framework enter/return seams identify nested modal ownership. The Press Start
callback gives an accepted input priority over its idle loop. Writes only a
fresh private AOT directory.
"""
from __future__ import annotations
from pathlib import Path
import re
import struct
from aot_stage import ELF_SHA256, plain_path, sha

from native_input_plan import KEYBOARD_WORDS


def prioritize_start(text):
    # The accepted action already selected stage 2. Keep the two motion updates
    # and return delay slot, but prevent idle fade from overwriting that action.
    branch = ('    { const bool t = c.r[15].d[0] != 0ull; set32(c.r[2], 0u - 1u);'
              '  if (t) { goto L_002D3930; } }\n')
    if text.count(branch) != 1:
        raise ValueError('missing/duplicate Press Start idle branch')
    return text.replace(branch, branch.replace('!= 0ull;', '!= 0ull || ld16(c.r[16].w[0]) == 2u;'), 1)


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
    files['unit_000D.cpp'] = retire(transfers, 0x134d30, 0x13520c).encode()


def transform(stage, elf):
    data = plain_path(elf).read_bytes()
    if len(data) != 9974324 or sha(data) != ELF_SHA256:
        raise ValueError('unsupported actual ELF')
    for pc, word in KEYBOARD_WORDS.items():
        if struct.unpack_from('<I', data, pc-0xff000)[0] != word:
            raise ValueError('native menu opcode drift')
    files = stage.inputs
    result = dict(files)
    result['unit_0074.cpp'] = prioritize_start(files['unit_0074.cpp'].decode()).encode()
    result['unit_000D.cpp'] = bind_backdrop_sources(result['unit_000D.cpp'].decode()).encode()
    retire_backdrop_transfers(result)
    from instrument_native_capture_units import instrument_unit as native_capture
    result['unit_000D.cpp'] = native_capture(result['unit_000D.cpp'].decode(), data).encode()
    project=Path(__file__).resolve().parents[1]
    from instrument_pointer_units import DESKTOP_SOURCES
    receipt = {'adapter_sources': {n: sha((project/n).read_bytes()) for n in DESKTOP_SOURCES}, 'format': 'at1-menu-keyboard-v1', 'elf_sha256': ELF_SHA256,
               'instrumenter_sha256': sha(Path(__file__).read_bytes()),
               'desktop_modal': True, 'keyboard_only': True, 'native_actions_replaced': False}
    return stage.publish(result, receipt)
