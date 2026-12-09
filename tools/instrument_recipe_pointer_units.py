#!/usr/bin/env python3
"""Emit exact-retail recipe observations for the desktop input coordinator.

Standalone mode uses the original pinned AOT. --desktop-modal composes with the
desktop pointer and dialogue stages and adds Items, Shop and quantity hooks.
"""
from __future__ import annotations
import argparse
import json
from pathlib import Path
from aot_stage import (
    AotStage, ELF_SHA256, file_hashes, load_sibling, plain_path, replace_once,
    retail_elf_binding, sha, source_block,
)
import instrument_pointer_units as pointer


_INPUT_SOURCE_PROFILES = load_sibling(__file__, 'input_source_profiles')
RECIPE_MODULE = _INPUT_SOURCE_PROFILES.RECIPE_MODULE
RECIPE_DESKTOP_SOURCES = _INPUT_SOURCE_PROFILES.RECIPE_DESKTOP_SOURCES

UNIT_SHA256 = {
    'unit_0071.cpp': 'e44718855b43b5f703abe928de40c7d11d95526c46ced1ff2f830dcaa1a5e3c5',
    'unit_0005.cpp': '54a7949da91f9bf48d99fa5b0fcc4754b7656c11ed64c233ce1283999ef01c69',
    'unit_0007.cpp': '18d9161be631d24d2bd5c30e5f4937ea8fecb7ace482be49b85b33bfdc1b1ce6',
    'unit_0010.cpp': '1e8d3164c7e3be462823609f080ad5c6e70ba72e552fd7f4049e8a383d5407b7',
    'unit_0084.cpp': '827ad183af5e7ec78077bc62fc42d122dca4fae7f8ec827048f793c88b0b179f',
    'unit_0085.cpp': '296a749dd7d8e14e7b67bffdc9100b0cc7bfc04b20e971cb442f32ab9c22ce22',
}
TARGET_UNIT_SHA256 = {'unit_0082.cpp': '0204c88621c6a6d7f6f464e7a82b821192a8304673200cc226dcaeab99af8b13', 'unit_0077.cpp': 'd70673137ea00cf15e4cd9c39f582ccc75d0916e9723a26d8c92912cae5d8288', 'unit_0070.cpp': '5b0757d83695d3e2e153e7cba4c7d0f91f3e67c9a3c9aa90ceec57112c8725ba', 'unit_008A.cpp': '63b457cd709320491467f222e4b1a3130e812852436750a6e15ec3606f480b0d'}
QUANTITY_SITES = {'unit_0007.cpp': (0x11f7e4,0x11fa74), 'unit_0082.cpp': (0x30944c,0x309578)}
SHOP_SITES = {'unit_0077.cpp': (0x2dc1f0,0x2dcc9c)}
TARGET_SITES = {"unit_0070.cpp": (0x2c20cc, 0x2c22a4, 0x2c22d4, 0x2c1014), "unit_008A.cpp": (0x3285d8, 0x328628), "unit_0005.cpp": (0x11715c,)}
TARGET_WORDS = {0x11e900:0x8defea30,0x11e904:0x31ef4000,0x30944c:0x27bdffe0,0x309578:0x0c044e2d,0x11f7e4:0x27bdfff0,0x11fa74:0xdfbf0008,0x2dc1f0:0x27bdfff0,0x2dcc9c:0x27bdfff0,0x2c1014:0x0c044e2d,0x2c20cc:0x27bdffe0,0x2c22a4:0x27bdffe0,0x2c22d4:0xdfb00000,0x3285d8:0x00108400,0x328628:0x340cd6c0,0x11715c:0x100007a1}
SITES = {
    'unit_0005.cpp': [(0x117e68, 'row_rendered')],
    'unit_0010.cpp': [(0x142338, 'list_begin'), (0x142704, 'list_rendered')],
    'unit_0084.cpp': [(0x312ec8, 'recipe_enter'), (0x3132e8, 'before_mapping'), (0x313558, 'recipe_return')],
    'unit_0085.cpp': [(0x317488, 'allocation_ready'), (0x317490, 'allocation_retire')],
}
WORDS = {0x11e870: 0x8defea30, 0x3132e8: 0x000f7840, 0x142f00: 0x27bdffe0}
ITEM_SITES = {'unit_0071.cpp': (0x2c54a4, 0x2c4ca8, 0x2c54bc, 0x2c44cc, 0x2c479c, 0x2c4ad0)}
DESKTOP_SITES = {'items': ITEM_SITES, 'shop': SHOP_SITES, 'shop_quantity': QUANTITY_SITES,
                 'items_target': TARGET_SITES}
RECEIPT = 'at1-recipe-pointer-instrumentation.json'
PREFIX, READ, SUFFIX = pointer.READ_PREFIX, pointer.READ, pointer.AND


def elf_binding(path):
    receipt = retail_elf_binding(plain_path(path).read_bytes(), WORDS | TARGET_WORDS,
                                 opcode_error='original instruction drift {:08x}')
    del receipt['words']
    return receipt



def desktop_original(name, current):
    """Authenticate overlapping COMPLETE upstream transforms, not receipt claims."""
    import instrument_dialogue_pointer_units as dialogue
    if name == 'unit_0005.cpp':
        import instrument_widescreen_units as wide
        # The complete widescreen inverse owns its own exact seams. Recipe
        # retains the transformed predecessor, but verifies the original unit
        # against its independent pin below before publishing any new hooks.
        raw = wide.composition_original(name, current)
        expected = current
    elif name == 'unit_0007.cpp':
        raw = current.removeprefix(pointer.DESKTOP_INCLUDE)
        operand = 'ld32((c.r[15].w[0] - 5584u))'
        replacement = f"    set32(c.r[15], {pointer.desktop_selector_read('selector_pressed', operand)});\n"
        raw = raw.replace(replacement, pointer.READ)
        expected = pointer.DESKTOP_INCLUDE + raw.replace(pointer.READ_PREFIX+pointer.READ+pointer.AND, pointer.READ_PREFIX+replacement+pointer.AND, 1)
    elif name in dialogue.UNIT_SHA256:
        return pointer.dialogue_original(name, current)
    else:
        raw = expected = current
    if sha(raw.encode()) != (UNIT_SHA256 | TARGET_UNIT_SHA256).get(name) or expected != current:
        raise ValueError('pinned complete desktop AOT unit drift: '+name)
    return raw


def observer_calls(name, desktop_modal):
    for pc, seam in SITES.get(name, ()):
        yield pc, f'recipe_observe(c, ps2::at1_recipe_pointer::Seam::{seam}, {pointer.RAM})'
    if desktop_modal:
        for method, sites in DESKTOP_SITES.items():
            for pc in sites.get(name, ()):
                yield pc, f'{method}_observe(c, 0x{pc:x}u, {pointer.RAM})'


def edit_unit(name, text, desktop_modal, *, reverse=False):
    for pc, call in observer_calls(name, desktop_modal):
        label = f'L_{pc:08X}:\n'
        bound = label + f'    {pointer.DESKTOP_SESSION}.{call};\n'
        text = replace_once(text, bound, label) if reverse else replace_once(text, label, bound)

    if name != 'unit_0007.cpp':
        return text
    pressed = 'ld32((c.r[15].w[0] - 5584u))'
    repeated = 'ld32((c.r[14].w[0] + 8u))'
    if desktop_modal:
        edits = [(0x11e8f0, 0x11e934, pressed, pointer.desktop_selector_read('selector_cancel_pressed', pressed), 1)]
        for operand, count in ((pressed, 2), (repeated, 4)):
            call = f'{pointer.DESKTOP_SESSION}.shop_quantity_pressed(c, {pointer.RAM}, {operand})'
            edits.append((0x11f7e4, 0x11fa80, operand, call, count))
    else:
        edits = [(0x11e830, 0x11e8c0, pressed, pointer.desktop_selector_read('selector_pressed', pressed), 1)]
    for start, end, operand, call, count in edits:
        old, new = (call, operand) if reverse else (operand, call)
        body = source_block(text, start, end)
        if body.count(old) != count:
            raise ValueError(f'expected {count} selector operands at {start:#x}')
        text = replace_once(text, body, body.replace(old, new))
    return text


def transform_unit(name, text, *, desktop_modal=False):
    if desktop_modal:
        desktop_original(name, text)
    elif sha(text.encode()) != UNIT_SHA256.get(name):
        raise ValueError('pinned AOT unit drift: ' + name)
    text = edit_unit(name, text, desktop_modal)
    return text if text.startswith(pointer.DESKTOP_INCLUDE) else pointer.DESKTOP_INCLUDE + text


def recipe_original(name, current):
    """Remove this stage's exact edits and authenticate the complete predecessor."""
    if not current.startswith(pointer.DESKTOP_INCLUDE):
        raise ValueError('missing desktop Recipe prefix: ' + name)
    # The selector already carries the desktop include from the pointer stage.
    text = current if name == 'unit_0007.cpp' else current[len(pointer.DESKTOP_INCLUDE):]
    predecessor = edit_unit(name, text, True, reverse=True)
    return desktop_original(name, predecessor)


def desktop_selector_original(current):
    # The standalone battle producer also accepts pointer output before Recipe.
    if '.shop_quantity_observe(' in current:
        return recipe_original('unit_0007.cpp', current)
    return desktop_original('unit_0007.cpp', current)


def instrument(folder, output, elf, *, desktop_modal=False):
    stage = AotStage(folder, output, RECEIPT)
    files = stage.inputs
    if any(b'at1_recipe_pointer' in b for n, b in files.items() if n.endswith('.cpp')):
        raise ValueError('already recipe-instrumented')
    binding = elf_binding(elf)
    transformed = dict(files)
    for name in (UNIT_SHA256 | (TARGET_UNIT_SHA256 if desktop_modal else {})):
        transformed[name] = transform_unit(name, files[name].decode(), desktop_modal=desktop_modal).encode()
    project = Path(__file__).resolve().parents[1]
    adapter_sources = {n: sha((project/n).read_bytes()) for n in RECIPE_DESKTOP_SOURCES}
    before = file_hashes(files)
    receipt = {'format': 'at1-recipe-pointer-output-v1', 'elf': binding,
               'input': before,
               'output': stage.output_hashes(transformed, before),
               'module': {n: sha((project/'native'/n).read_bytes()) for n in RECIPE_MODULE},
               'instrumenter_sha256': sha(Path(__file__).read_bytes()),
               'default_inert': False, 'desktop_modal': desktop_modal,
               'original_setter_adapter_required': False,
               'runtime_setter_header': 'ps2/recipe_pointer_setter.hpp',
               'adapter_sources': adapter_sources,
               'hooks': [f'PRE {pc:08X} {s}' for rows in SITES.values() for pc, s in rows] + ['READ 0011E870']}
    if desktop_modal:
        for method, sites in DESKTOP_SITES.items():
            receipt['hooks'].extend(f'PRE {pc:08X} {method}' for rows in sites.values() for pc in rows)
            if method == 'shop_quantity':
                receipt['hooks'].append('READ original numeric pressed operands x6')
    return stage.publish(transformed, receipt)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--input', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--desktop-modal', action='store_true', help='compose after exact desktop pointer+dialogue output')
    args = parser.parse_args()
    receipt = instrument(args.input, args.output, args.elf, desktop_modal=args.desktop_modal)
    print(json.dumps({'hooks': receipt['hooks'], 'files': len(receipt['output']), 'default_inert': receipt['default_inert']}))
