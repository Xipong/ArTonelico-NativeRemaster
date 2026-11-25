#!/usr/bin/env python3
"""Pinned retail battle command and Attack target seams. Outputs private AOT only.

Default-inert callbacks; parent owns modal/presentation/EE setter integration.
Supports raw text-ascii, pinned V14 and authenticated desktop/recipe composition.
No ELF/runtime/source input edits, no private generated code in public sources.
"""
from __future__ import annotations
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import shutil
import struct
from instrument_fastboot_units import plain_path, read_inputs
def _input_source_profiles():
    # Do not add a new search-path dependency beyond the existing fastboot
    # import contract. Load the adjacent manifest, not a global module.
    script = Path(__file__).with_name('input_source_profiles.py')
    if not script.is_file() or script.is_symlink():
        raise ValueError('input source profile helper missing/symlink')
    spec = importlib.util.spec_from_file_location('_at1_battle_pointer_source_profiles', script)
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


_INPUT_SOURCE_PROFILES = _input_source_profiles()
BATTLE_MODULE = _INPUT_SOURCE_PROFILES.BATTLE_MODULE

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
UNIT_SHA256 = {
    'unit_0007.cpp': '18d9161be631d24d2bd5c30e5f4937ea8fecb7ace482be49b85b33bfdc1b1ce6',
    'unit_0033.cpp': 'd36526c68f08a6fa264dcddd356117d9a25625274070050664c96ffd548d078b',
    'unit_0035.cpp': 'dc342138f76425e453549200051cddc51e5cf3d8577c8675bc79d77db32a3de1',
    'unit_0036.cpp': '5073b1f76cbe0db20c36061bc168e342486328bd4add3d5a86496b62193d44f9',
    'unit_000A.cpp': '8d528cccc6833abaae878ccb6eeadb0a86068796f5fef5a7930f662890de675b',
    'unit_0038.cpp': 'fe9f8ac217a5fc2424b60f37f4f02ee20b5b185873bb792acc671ed5d9ceee98',

    'unit_000B.cpp': 'b0e6a28749830c236883a1c58ee27d0d05a161338bd8b0cb74bc99532aba1aa6',
    'unit_0034.cpp': '913dd966659daa2d449519cd0a84bffb055dd9a98f76cedfd7b2dc01d059e874',
    'unit_006E.cpp': '4e96a9774630ffba18829dd173b6c76ffd492202af1cbe6e3a65dfcb6ccb23d4',
}
V14_SELECTOR_SHA256 = '966659ec18261874af3675f493228872bfc87a6d2af9f85d82feb8bf9adb0805'
SITES = {
    'unit_000B.cpp': [(0x12d134, 'primitive_drawn'), (0x12d08c, 'colored_primitive'), (0x12fe90, 'hse_thunk_return')],
    'unit_0033.cpp': [(0x1ced54, 'target_draw_begin'), (0x1cf648, 'target_draw_end')],
    'unit_0035.cpp': [(0x1d573c, 'body_enter'), (0x1d5104, 'actor_reset')],
    'unit_0036.cpp': [(0x1db800, 'body_renderer')],
    'unit_000A.cpp': [(0x12820c, 'hse_reserve_a'), (0x1285c0, 'hse_reserve_b'), (0x128728, 'body_drawn')],
    'unit_0038.cpp': [(0x1e2704, 'before_target_selector')],

    'unit_0034.cpp': [(0x1d04c8, 'command_enter'), (0x1d0698, 'command_ready'),
                      (0x1d07f0, 'command_return'), (0x1d12e4, 'target_enter'),
                      (0x1d15c8, 'target_return'), (0x1d149c, 'target_ready')],
    'unit_006E.cpp': [(0x2ba528, 'draw_begin'), (0x2ba8b8, 'draw_end'),
                      (0x2ba288, 'icon_enter'), (0x2ba510, 'label_drawn'),
                      (0x2b9df4, 'before_selector'), (0x2b9da8, 'before_ring_navigation')],
}
WORDS = {0x12d134: 0xdfb00010, 0x12d08c: 0x000e7900, 0x1d04c8: 0x27bdffa0, 0x1d0698: 0xdfb00010,
         0x1d07f0: 0x0260102d, 0x2ba288: 0x27bdfd80, 0x2ba510: 0xdfb00000,
         0x2b9df4: 0x0c047a0c, 0x11e870: 0x8defea30, 0x2baa74: 0x27bdfff0}
WORDS.update({0x2b9da8:0xde0f0430,0x2b9dc0:0x8defea28,0x2b9ddc:0x8defea28,0x11edf4:0x8deeea30,0x11ee34:0x8deeea30,
    0x1ced54: 0x27bdff40,
    0x1cf648: 0xdfb00070,
    0x1d149c: 0xdfb00000,
    0x1d573c: 0x27bdffa0,
    0x1d5104: 0x27bdfff0,
    0x1db800: 0x27bdffe0,
    0x12820c: 0x25af00b0,
    0x1285c0: 0x25af00b0,
    0x128728: 0x25ce0001,
    0x12fe90: 0xdfbf0000,
    0x1e2704: 0x27bdfff0,
    0x1e2730: 0x8defea30,
    0x1e2754: 0x8dcf0008,
    0x1e27d4: 0x8dcf0008,
})
INCLUDE = '#include "at1_battle_pointer.hpp"\n'
SESSION = 'ps2::at1_battle_pointer'
RECEIPT = 'at1-battle-pointer-instrumentation.json'


def sha(data):
    return hashlib.sha256(data).hexdigest()


def elf_binding(path):
    data = plain_path(path).read_bytes()
    if len(data) != 9974324 or sha(data) != ELF_SHA256:
        raise ValueError('unsupported actual ELF SHA-256/size')
    for pc, word in WORDS.items():
        if struct.unpack_from('<I', data, pc-0xff000)[0] != word:
            raise ValueError(f'original instruction drift {pc:08x}')
    return {'sha256': sha(data), 'size': len(data)}


def authenticate(name, text):
    digest = sha(text.encode())
    if digest == UNIT_SHA256.get(name):
        return
    if name == 'unit_000A.cpp':
        import instrument_widescreen_units as wide
        if sha(wide.visibility_original(text, name).encode()) == UNIT_SHA256[name]:
            return
    if name == 'unit_0033.cpp':
        import instrument_widescreen_units as wide
        if sha(wide.battle_burst_original(text).encode()) == UNIT_SHA256[name]:
            return
    if name == 'unit_0007.cpp':
        if digest == V14_SELECTOR_SHA256:
            return
        # The exact upstream inverse re-establishes the COMPLETE raw unit pin.
        # No caller-supplied hash or unverified receipt can bless changed bytes.
        import instrument_recipe_pointer_units as recipe
        try:
            recipe.desktop_selector_original(text)
            return
        except ValueError:
            # Standalone exact recipe transform also owns this same operand.
            raw = text.removeprefix('#include "at1_recipe_pointer.hpp"\n').replace(
                'ps2::at1_recipe_pointer::scoped_read(c, ld32((c.r[15].w[0] - 5584u)))',
                'ld32((c.r[15].w[0] - 5584u))')
            if sha(raw.encode()) == UNIT_SHA256[name] and recipe.transform_unit(name, raw) == text:
                return
    raise ValueError('pinned complete AOT unit drift: '+name)


def observer_original(name, current):
    """Recover a complete unit whose battle producer adds only notifications."""
    if name not in SITES:
        raise ValueError('unsupported battle observer unit')
    if sha(current.encode()) == UNIT_SHA256[name]:
        return current
    if not current.startswith(INCLUDE):
        raise ValueError('battle observer prefix drift')
    raw = current[len(INCLUDE):]
    for pc, seam in SITES[name]:
        label = f'L_{pc:08X}:\n'
        call = f'    {SESSION}::notify(c, {SESSION}::Seam::{seam});\n'
        raw = raw.replace(label + call, label, 1)
    authenticate(name, raw)
    if transform_unit(name, raw) != current:
        raise ValueError('pinned complete battle observer unit drift')
    return raw


def transform_unit(name, text):
    authenticate(name, text)
    if 'at1_battle_pointer' in text:
        raise ValueError('already battle-instrumented')
    for pc, seam in SITES.get(name, []):
        anchor = f'L_{pc:08X}:\n'
        if text.count(anchor) != 1:
            raise ValueError('native seam drift')
        text = text.replace(anchor, anchor + f'    {SESSION}::notify(c, {SESSION}::Seam::{seam});\n', 1)
    if name == 'unit_0007.cpp':
        lo, hi = text.index('L_0011E830:\n'), text.index('L_0011E8C0:\n')
        body = text[lo:hi]
        pattern = r'    set32\(c.r\[15\], ([^\n]+)\);\n(?=    c.r\[15\].d\[0\] = c.r\[15\].d\[0\] & 8192ull;)'
        body, count = re.subn(pattern, lambda m: f'    set32(c.r[15], {SESSION}::scoped_read(c, {m[1]}));\n', body)
        if count != 1:
            raise ValueError('exact local original confirm operand drift')
        text = text[:lo]+body+text[hi:]
    if name == 'unit_0038.cpp':
        lo, hi = text.index('L_001E2704:\n'), text.index('L_001E2730:\n')
        body = text[lo:hi]
        operand = 'ld32((c.r[15].w[0] - 5584u))'
        if body.count(operand) != 1:
            raise ValueError('exact target confirm operand drift')
        body = body.replace(operand, f'{SESSION}::scoped_read(c, {operand})')
        text = text[:lo]+body+text[hi:]
        lo, hi = text.index('L_001E2730:\n'), text.index('L_001E2750:\n')
        body = text[lo:hi]
        if body.count(operand) != 1:
            raise ValueError('exact target cancel operand drift')
        text = text[:lo]+body.replace(operand, f'{SESSION}::scoped_cancel_read(c, {operand})')+text[hi:]
        operand='ld32((c.r[14].w[0] + 8u))'
        for start,end,down in [(0x1e2750,0x1e2784,'false'),(0x1e27d0,0x1e2804,'true')]:
            lo,hi=text.index(f'L_{start:08X}:\n'),text.index(f'L_{end:08X}:\n')
            body=text[lo:hi]
            if body.count(operand)!=1:raise ValueError('exact target navigation operand drift')
            text=text[:lo]+body.replace(operand,f'{SESSION}::scoped_navigation_read(c, {operand}, {down})')+text[hi:]
    if name in ('unit_006E.cpp','unit_0007.cpp'):
        sites = [(0x2b9da8,0x2b9ddc,0x2b9dc0),(0x2b9ddc,0x2b9df0,0x2b9ddc)] if name=='unit_006E.cpp' else [(0x11ede4,0x11ee1c,0x11edf4),(0x11ee34,0x11ee5c,0x11ee34)]
        operand='ld32((c.r[15].w[0] - '+('5592' if name=='unit_006E.cpp' else '5584')+'u))'
        for start,end,pc in sites:
            lo,hi=text.index(f'L_{start:08X}:\n'),text.index(f'L_{end:08X}:\n')
            body=text[lo:hi]
            if body.count(operand)!=1:raise ValueError('ring navigation operand drift')
            text=text[:lo]+body.replace(operand,f'{SESSION}::scoped_ring_read(c, {operand}, 0x{pc:x}u)')+text[hi:]
    return INCLUDE + text


def selector_predecessor(current):
    """Recover the exact pre-battle selector, including current ring operands."""
    name = 'unit_0007.cpp'
    if not current.startswith(INCLUDE):
        raise ValueError('missing battle selector include')
    predecessor = current[len(INCLUDE):]
    operand = 'ld32((c.r[15].w[0] - 5584u))'
    for pc in (0x11edf4, 0x11ee34):
        wrapped = f'{SESSION}::scoped_ring_read(c, {operand}, 0x{pc:x}u)'
        if predecessor.count(wrapped) != 1:
            raise ValueError('exact battle selector ring operand drift')
        predecessor = predecessor.replace(wrapped, operand, 1)
    import instrument_pointer_units as pointer
    desktop = f'{pointer.DESKTOP_SESSION}.selector_pressed(c, {pointer.MUTABLE_RAM}, {operand})'
    for read in (operand, desktop):
        wrapped = f'    set32(c.r[15], {SESSION}::scoped_read(c, {read}));\n'
        if predecessor.count(wrapped) != 1:
            continue
        candidate = predecessor.replace(wrapped, f'    set32(c.r[15], {read});\n', 1)
        authenticate(name, candidate)
        if transform_unit(name, candidate) == current:
            return candidate
    raise ValueError('complete battle selector replay drift')


def instrument(folder, output, elf):
    folder, output = plain_path(folder), plain_path(output)
    if output.exists() or output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('fresh non-overlapping output required')
    files = read_inputs(folder)
    if RECEIPT in files or any(b'at1_battle_pointer' in b for n,b in files.items() if n.endswith('.cpp')):
        raise ValueError('already battle-instrumented')
    binding = elf_binding(elf)
    transformed = dict(files)
    for name in UNIT_SHA256:
        transformed[name] = transform_unit(name, files[name].decode()).encode()
    project = Path(__file__).resolve().parents[1]
    receipt = {'format': 'at1-battle-pointer-output-v1', 'elf': binding,
               'input': {n: sha(b) for n,b in files.items()},
               'output': {n: sha(b) for n,b in transformed.items()},
               'module': {n: sha((project/'native'/n).read_bytes()) for n in BATTLE_MODULE},
               'instrumenter_sha256': sha(Path(__file__).read_bytes()),
               'default_inert': True, 'native_setter_required': '002BAA74(W, ordinal)',
               'native_target_setter_required': '001E268C(T, targetID)',
               'supported': ['drawn enabled ring command -> original selector',
                             'drawn single-enemy Attack target -> original confirm/commit'],
               'unsupported': ['group/self/dead/special target kinds', 'alternate 3D model renderers'],
               'hooks': [f'PRE {pc:08X} {s}' for rows in SITES.values() for pc,s in rows] + ['READ 0011E870', 'READ 001E2710']}
    if files != read_inputs(folder):
        raise ValueError('input changed during copy')
    output.parent.mkdir(parents=True, exist_ok=True)
    output.mkdir()
    try:
        for name,data in transformed.items():
            with (output/name).open('xb') as stream:
                stream.write(data)
        with (output/RECEIPT).open('x') as stream:
            json.dump(receipt, stream, indent=2)
            stream.write('\n')
    except BaseException:
        shutil.rmtree(output)
        raise
    return receipt


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--input', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--elf', type=Path, required=True)
    args = parser.parse_args()
    receipt = instrument(args.input, args.output, args.elf)
    print(json.dumps({'hooks':receipt['hooks'], 'files':len(receipt['output']), 'default_inert':True}))

