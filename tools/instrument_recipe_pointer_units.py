#!/usr/bin/env python3
"""Optional exact-retail recipe observation/read seams, inert without parent hooks.

Standalone input is the pinned retail text-ascii AOT set; --desktop-modal instead
requires the authenticated desktop pointer/dialogue output for overlapping units.
Never edits input/ELF/runtime. Standalone hooks are default-inert. --desktop-modal
composes after the exact desktop pointer/dialogue transforms and routes into the
coordinator plus its checked kernel setter. Parent owns staging/build/runtime.
"""
from __future__ import annotations
import argparse
import hashlib
import importlib.util
import json
import re
from pathlib import Path
import shutil
import struct
from instrument_fastboot_units import plain_path, read_inputs
def _input_source_profiles():
    # Do not add a new search-path dependency beyond the existing fastboot
    # import contract. Load the adjacent manifest, not a global module.
    script = Path(__file__).with_name('input_source_profiles.py')
    if not script.is_file() or script.is_symlink():
        raise ValueError('input source profile helper missing/symlink')
    spec = importlib.util.spec_from_file_location('_at1_recipe_pointer_source_profiles', script)
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


_INPUT_SOURCE_PROFILES = _input_source_profiles()
RECIPE_MODULE = _INPUT_SOURCE_PROFILES.RECIPE_MODULE
RECIPE_DESKTOP_SOURCES = _INPUT_SOURCE_PROFILES.RECIPE_DESKTOP_SOURCES

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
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
RECEIPT = 'at1-recipe-pointer-instrumentation.json'
PREFIX = '    c.r[15].sd[0] = static_cast<std::int32_t>(0x00AE0000u);\n'
READ = '    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));\n'
SUFFIX = '    c.r[15].d[0] = c.r[15].d[0] & 8192ull;\n'


def sha(data):
    return hashlib.sha256(data).hexdigest()


def elf_binding(path):
    data = plain_path(path).read_bytes()
    if len(data) != 9974324 or sha(data) != ELF_SHA256:
        raise ValueError('unsupported actual ELF SHA-256/size')
    for pc, word in (WORDS | TARGET_WORDS).items():
        if struct.unpack_from('<I', data, pc-0xff000)[0] != word:
            raise ValueError(f'original instruction drift {pc:08x}')
    return {'sha256': sha(data), 'size': len(data)}


def desktop_original(name, current):
    """Authenticate overlapping COMPLETE upstream transforms, not receipt claims."""
    import instrument_pointer_units as pointer
    import instrument_dialogue_pointer_units as dialogue
    if name == 'unit_0005.cpp':
        import instrument_widescreen_units as wide
        raw = current
        if raw.startswith(wide.INCLUDE):
            raw = wide.category_arrow_stage(raw[len(wide.INCLUDE):], inverse=True)
            if wide.GAUGE_TINT_CALL in raw:
                raw = wide.encounter_tint_stage(raw, inverse=True)
            if wide.GAUGE_PACKET_CALL in raw:
                raw = wide.encounter_packet_stage(raw, inverse=True)
            raw = raw.replace(".category_panel_xyz(", ".party_panel_xyz(")
            for pc, unit, lo, hi, base, offset, expression in wide.VALUE_SITES:
                if unit != '0005':
                    continue
                a, b = raw.index(f'L_{lo:08X}:\n'), raw.index(f'L_{hi:08X}:\n')
                old = f'    st64((c.r[{base}].w[0] + {offset}u), c.r[14].d[0]);\n'
                new = wide.hud_value_store(old, expression, base, offset)
                body = raw[a:b]
                if body.count(new) != 1:
                    raise ValueError(f'exact wide/recipe XYZ seam drift {pc:08X}')
                raw = raw[:a] + body.replace(new, old, 1) + raw[b:]
        # Only exact inverse transformations followed by the original complete
        # unit pin admit the known wide variant. No arbitrary fresh hash trust.
        expected = current
    elif name == 'unit_0007.cpp':
        raw = current.removeprefix(pointer.DESKTOP_INCLUDE)
        replacement = f'    set32(c.r[15], {pointer.DESKTOP_SESSION}.selector_pressed(c, {pointer.MUTABLE_RAM}, ld32((c.r[15].w[0] - 5584u))));\n'
        raw = raw.replace(replacement, pointer.READ)
        expected = pointer.DESKTOP_INCLUDE + raw.replace(pointer.READ_PREFIX+pointer.READ+pointer.AND, pointer.READ_PREFIX+replacement+pointer.AND, 1)
    elif name in dialogue.UNIT_SHA256:
        upstream = current.replace(pointer.DESKTOP_INCLUDE, dialogue.INCLUDE, 1).replace(pointer.DESKTOP_SESSION, dialogue.NAMESPACE)
        raw = upstream.removeprefix(dialogue.INCLUDE)
        raw = raw.replace(f'    set32(c.r[15], {dialogue.NAMESPACE}.pressed_read(c, {pointer.RAM}, ld32((c.r[15].w[0] - 5584u))));\n', dialogue.READ)
        raw = re.sub(r'^    '+re.escape(dialogue.NAMESPACE)+r'\.(?:before_draw|after_draw|native_lifetime)\([^;\n]+\);\n', '', raw, flags=re.M)
        raw = re.sub(re.escape(dialogue.NAMESPACE)+r'\.native_lifetime\([^;]+; ', '', raw)
        expected = dialogue.transform_unit(name, raw).replace(dialogue.INCLUDE, pointer.DESKTOP_INCLUDE, 1).replace(dialogue.NAMESPACE, pointer.DESKTOP_SESSION)
        # Replay with the retained safe-area call first; only then invert the
        # exact reviewed text edit to compare our original complete-unit pin.
        raw = dialogue.original_unit(name, raw)
    else:
        raw = expected = current
    if sha(raw.encode()) != (UNIT_SHA256 | TARGET_UNIT_SHA256)[name] or expected != current:
        raise ValueError('pinned complete desktop AOT unit drift: '+name)
    return raw


def desktop_selector_original(current):
    """Authenticate pointer-only or complete desktop Recipe selector output.

    The latter also owns cancel/numeric reads and quantity lifetime hooks. Undo
    only those exact insertions, pin the complete predecessor, then replay the
    producer byte-for-byte; missing/extra/modified hooks are never accepted.
    """
    name = 'unit_0007.cpp'
    try:
        return desktop_original(name, current)
    except ValueError:
        pass
    predecessor = current
    for pc in QUANTITY_SITES[name]:
        call = f'    ps2::at1_desktop_pointer::session().shop_quantity_observe(c, 0x{pc:x}u, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n'
        anchor = f'L_{pc:08X}:\n'+call
        if predecessor.count(anchor) != 1:
            raise ValueError('exact desktop Recipe selector hook drift')
        predecessor = predecessor.replace(anchor, f'L_{pc:08X}:\n', 1)
    for method, ram, expressions in (
            ('selector_cancel_pressed', 'std::span<std::uint8_t>', ('ld32((c.r[15].w[0] - 5584u))',)),
            ('shop_quantity_pressed', 'std::span<const std::uint8_t>',
             ('ld32((c.r[15].w[0] - 5584u))', 'ld32((c.r[14].w[0] + 8u))'))):
        for expression in expressions:
            wrapped = f'ps2::at1_desktop_pointer::session().{method}(c, {ram}(ps2::PS2_RAM, ps2::kRamSize), {expression})'
            predecessor = predecessor.replace(wrapped, expression)
    raw = desktop_original(name, predecessor)
    if transform_unit(name, predecessor, desktop_modal=True) != current:
        raise ValueError('complete desktop Recipe selector replay drift')
    return raw


def desktop_row_original(current):
    """Authenticate the complete recipe/Items row producer for UI/name consumers."""
    import instrument_pointer_units as pointer
    name = 'unit_0005.cpp'
    if not current.startswith(pointer.DESKTOP_INCLUDE):
        raise ValueError('missing desktop Recipe row prefix')
    predecessor = current[len(pointer.DESKTOP_INCLUDE):]
    calls = [(pc, f'    ps2::at1_desktop_pointer::session().recipe_observe(c, ps2::at1_recipe_pointer::Seam::{seam}, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n')
             for pc, seam in SITES[name]]
    calls += [(pc, f'    ps2::at1_desktop_pointer::session().items_target_observe(c, 0x{pc:x}u, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n')
              for pc in TARGET_SITES[name]]
    for pc, call in calls:
        anchor = f'L_{pc:08X}:\n' + call
        if predecessor.count(anchor) != 1:
            raise ValueError('exact desktop Recipe row hook drift')
        predecessor = predecessor.replace(anchor, f'L_{pc:08X}:\n', 1)
    raw = desktop_original(name, predecessor)
    if transform_unit(name, predecessor, desktop_modal=True) != current:
        raise ValueError('complete desktop Recipe row replay drift')
    return raw


def transform_unit(name, text, *, desktop_modal=False):
    pins=UNIT_SHA256 | (TARGET_UNIT_SHA256 if desktop_modal else {})
    original = desktop_original(name, text) if desktop_modal and name in pins else text
    if name not in pins or sha(original.encode()) != pins[name]:
        raise ValueError('pinned AOT unit drift: '+name)
    for pc, seam in SITES.get(name, []):
        anchor = f'L_{pc:08X}:\n'
        if text.count(anchor) != 1:
            raise ValueError('exact native seam drift')
        call = (f'    ps2::at1_desktop_pointer::session().recipe_observe(c, ps2::at1_recipe_pointer::Seam::{seam}, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n' if desktop_modal else f'    ps2::at1_recipe_pointer::notify(c, ps2::at1_recipe_pointer::Seam::{seam});\n')
        text = text.replace(anchor, anchor + call, 1)
    if name == 'unit_0071.cpp' and desktop_modal:
        for pc in (0x2c54a4, 0x2c4ca8, 0x2c54bc, 0x2c44cc, 0x2c479c, 0x2c4ad0):
            anchor = f'L_{pc:08X}:\n'
            if text.count(anchor) != 1:
                raise ValueError('exact Items native seam drift')
            text = text.replace(anchor, anchor + f'    ps2::at1_desktop_pointer::session().items_observe(c, 0x{pc:x}u, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n', 1)
    if desktop_modal:
        for pc in QUANTITY_SITES.get(name, ()):
            anchor=f'L_{pc:08X}:\n'
            if text.count(anchor)!=1:raise ValueError('exact Shop quantity seam drift')
            text=text.replace(anchor,anchor+f'    ps2::at1_desktop_pointer::session().shop_quantity_observe(c, 0x{pc:x}u, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n',1)
        if name=='unit_0007.cpp':
            a,b=text.index('L_0011E8F0:\n'),text.index('L_0011E934:\n')
            body=text[a:b];old='ld32((c.r[15].w[0] - 5584u))'
            if body.count(old)!=1:raise ValueError('exact Shop selector cancel read drift')
            body=body.replace(old,'ps2::at1_desktop_pointer::session().selector_cancel_pressed(c, std::span<std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize), '+old+')')
            text=text[:a]+body+text[b:]
            a,b=text.index('L_0011F7E4:\n'),text.index('L_0011FA80:\n')
            body=text[a:b]
            for expr,count in [('ld32((c.r[15].w[0] - 5584u))',2),('ld32((c.r[14].w[0] + 8u))',4)]:
                if body.count(expr)!=count:raise ValueError('exact numeric pressed operand drift')
                body=body.replace(expr,'ps2::at1_desktop_pointer::session().shop_quantity_pressed(c, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize), '+expr+')')
            text=text[:a]+body+text[b:]
        for pc in SHOP_SITES.get(name, ()):
            anchor=f'L_{pc:08X}:\n'
            if text.count(anchor)!=1:raise ValueError('exact Shop source seam drift')
            text=text.replace(anchor,anchor+f'    ps2::at1_desktop_pointer::session().shop_observe(c, 0x{pc:x}u, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n',1)
        for pc in TARGET_SITES.get(name, ()):
            anchor = f'L_{pc:08X}:\n'
            if text.count(anchor) != 1:
                raise ValueError('exact Items target source seam drift')
            text = text.replace(anchor, anchor + f'    ps2::at1_desktop_pointer::session().items_target_observe(c, 0x{pc:x}u, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n', 1)
    if name == 'unit_0007.cpp' and not desktop_modal:
        start, end = text.index('L_0011E830:'), text.index('L_0011E8C0:')
        body = text[start:end]
        anchor = PREFIX+READ+SUFFIX
        if body.count(anchor) != 1:
            raise ValueError('exact local confirm operand drift')
        body = body.replace(anchor, PREFIX + '    set32(c.r[15], ps2::at1_recipe_pointer::scoped_read(c, ld32((c.r[15].w[0] - 5584u))));\n' + SUFFIX, 1)
        text = text[:start]+body+text[end:]
    if desktop_modal:
        return text if text.startswith('#include "at1_desktop_pointer.hpp"\n') else '#include "at1_desktop_pointer.hpp"\n'+text
    return '#include "at1_recipe_pointer.hpp"\n' + text


def instrument(folder, output, elf, *, desktop_modal=False):
    folder, output = plain_path(folder), plain_path(output)
    if output.exists() or output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('fresh non-overlapping output required')
    files = read_inputs(folder)
    if RECEIPT in files or any(b'at1_recipe_pointer' in b for n, b in files.items() if n.endswith('.cpp')):
        raise ValueError('already recipe-instrumented')
    binding = elf_binding(elf)
    transformed = dict(files)
    for name in (UNIT_SHA256 | (TARGET_UNIT_SHA256 if desktop_modal else {})):
        transformed[name] = transform_unit(name, files[name].decode(), desktop_modal=desktop_modal).encode()
    project = Path(__file__).resolve().parents[1]
    adapter_sources = {}
    if desktop_modal:
        adapter_sources = {n: sha((project/n).read_bytes()) for n in RECIPE_DESKTOP_SOURCES}
    receipt = {'format': 'at1-recipe-pointer-output-v1', 'elf': binding,
               'input': {n: sha(b) for n, b in files.items()},
               'output': {n: sha(b) for n, b in transformed.items()},
               'module': {n: sha((project/'native'/n).read_bytes()) for n in RECIPE_MODULE},
               'instrumenter_sha256': sha(Path(__file__).read_bytes()),
               'default_inert': not desktop_modal, 'desktop_modal': desktop_modal,
               'original_setter_adapter_required': not desktop_modal,
               'runtime_setter_header': 'ps2/recipe_pointer_setter.hpp',
               'adapter_sources': adapter_sources,
               'hooks': [f'PRE {pc:08X} {s}' for rows in SITES.values() for pc, s in rows] + ['READ 0011E870'] + ([f'PRE {pc:08X} items' for pc in (0x2c54a4, 0x2c4ca8, 0x2c54bc, 0x2c44cc, 0x2c479c, 0x2c4ad0)] if desktop_modal else []) + ([f'PRE {pc:08X} shop' for rows in SHOP_SITES.values() for pc in rows] if desktop_modal else []) + ([f'PRE {pc:08X} shop_quantity' for rows in QUANTITY_SITES.values() for pc in rows]+['READ original numeric pressed operands x6'] if desktop_modal else []) + ([f'PRE {pc:08X} items_target' for rows in TARGET_SITES.values() for pc in rows] if desktop_modal else [])}
    if files != read_inputs(folder):
        raise ValueError('generated input changed during copy')
    output.parent.mkdir(parents=True, exist_ok=True)
    output.mkdir()
    try:
        for name, data in transformed.items():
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
    parser.add_argument('--desktop-modal', action='store_true', help='compose after exact desktop pointer+dialogue output')
    args = parser.parse_args()
    receipt = instrument(args.input, args.output, args.elf, desktop_modal=args.desktop_modal)
    print(json.dumps({'hooks': receipt['hooks'], 'files': len(receipt['output']), 'default_inert': receipt['default_inert']}))






