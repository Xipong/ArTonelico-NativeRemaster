#!/usr/bin/env python3
"""Bind caption source identities for the final native screen authors.

The binding authenticates retail records and current UI/name predecessors.
The final screen stage submits completed native captions in draw order.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
from build_native_labels import PROFILE, profile, elf_reader, load
from instrument_text_units import instrument_hymmnos_packets, inventory

UNIT = 'unit_0006.cpp'

def sha(b): return hashlib.sha256(b).hexdigest()

def name_list_original(source, elf):
    """Recover a pinned original through exact current name/UI/desktop owners."""
    import instrument_ui_text_units as ui
    import instrument_name_text_units as names
    original = names.consumer_original(source)
    # The UI native-list producer owns its direct draw insertion. Import its
    # current bytes; changing that owner cannot be accepted by a fresh unit hash.
    profile = ui.active_profile()
    page = ui.system_page_binding(profile,profile.validate(elf))
    page_prefix = '#include "at1_system_menu.hpp"\n' + ui.system_page_prefix(page)
    insertion = 'L_001163E4:\n' + ui.native_list_insertion()
    if not original.startswith(page_prefix) or original.count(insertion) != 1:
        raise ValueError('label complete UI predecessor drift; regenerate from CURRENT UI producer')
    predecessor = ui.native_list_original(original[len(page_prefix):])
    raw = names.reviewed_original(predecessor)
    if page_prefix + ui.instrument_native_list(predecessor) != original:
        raise ValueError('label complete UI/name predecessor drift')
    return raw


def validate_complete_consumers(sources, elf):
    """Authenticate current canonical predecessors, not an r3 output whitelist."""
    raw = name_list_original(sources['unit_0005.cpp'], elf)
    # This unit is pristine in the canonical preceding text/UI/name/wide/audio
    # producers. Pin the complete original dispatch, body and all other cases.
    import instrument_widescreen_units as wide
    original = wide.composition_original('unit_0006.cpp',sources['unit_0006.cpp'])
    if sha(original.encode()) != '1455e7f249d701dc09bfd907d0c158a4bf6ecf8fbe7746656a4a887282070934':
        raise ValueError('label complete original type0 consumer drift')
    return {'unit_0005.cpp': raw, 'unit_0006.cpp': original}


def validate_aot(sources, p, elf):
    if any('#include "at1_texture_labels.hpp"' in sources[n] for n in (UNIT, 'unit_0005.cpp')):
        raise ValueError('native labels already bound')
    originals = validate_complete_consumers(sources, elf)
    for span in p['aot_spans']:
        name = f"unit_{span['unit']}.cpp"
        text = originals[name] if name in originals else sources[name]
        begin, end = (f"L_{int(span[k], 16):08X}:\n" for k in ('begin', 'end'))
        if text.count(begin) != 1 or text.count(end) != 1:
            raise ValueError('missing label source AOT span')
        if sha(text[text.index(begin):text.index(end)].encode()) != span['sha256']:
            raise ValueError('native label complete AOT consumer drift: ' + span['name'])


def input_source_identity():
    # Preserve explicit spec imports: load only the exact adjacent helper.
    import importlib.util
    spec = importlib.util.spec_from_file_location(
        '_at1_instrument_input_identity', Path(__file__).with_name('instrument_input_identity.py'))
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper

def snapshot(folder, elf, binding_path=PROFILE):
    p, digest = profile(binding_path)
    elf_reader(Path(elf).read_bytes(), p)
    files = inventory(Path(folder))
    sources = {n: (Path(folder) / n).read_text() for n in files if n.endswith('.cpp')}
    validate_aot(sources, p, Path(elf).read_bytes())
    return {'format': 'at1-texture-label-unit-input-v1', 'elf_sha256': p['elf_sha256'], 'profile_sha256': digest, 'files': files,
            'source_identity': input_source_identity().capture(Path(__file__).resolve().parents[1], 'texture_label')}

def initializer(raw):
    return '{' + ','.join(str(n) for n in raw) + '}'

def prefix(elf, p, digest):
    read = elf_reader(elf, p)
    lines = ['#include "at1_texture_labels.hpp"', 'namespace {']
    guards = []
    for i, span in enumerate(p['source_spans']):
        a = int(span['begin'], 16); raw = read(a, span['size'])
        lines.append(f'constexpr std::uint8_t at1_label_guard_{i}[] = {initializer(raw)};')
        guards.append((a, f'at1_label_guard_{i}'))
    # Actual dispatcher and native resource registry records/path strings, not
    # a palette/name/dimension heuristic. Contents are from the exact ELF.
    addresses = [(0x968110, 8)]
    for a in p['assets']:
        address = int(a['registry'], 16)
        addresses.append((address, 12))
        ptr = struct.unpack_from('<I', read(address, 12), 8)[0]
        name = read(ptr, 160).split(b'\0', 1)[0] + b'\0'
        addresses.append((ptr, len(name)))
    for j, (a, count) in enumerate(addresses, len(guards)):
        lines.append(f'constexpr std::uint8_t at1_label_guard_{j}[] = {initializer(read(a, count))};')
        guards.append((a, f'at1_label_guard_{j}'))
    lines.append('constexpr ps2::at1_texture_labels::Guard at1_label_guards[] = {' + ','.join(f'{{0x{a:08x}u,{name}}}' for a,name in guards) + '};')
    lines.append('constexpr ps2::at1_texture_labels::Source at1_label_sources[] = {')
    for s in p['labels']:
        paint = s.get('paint', 'menu').replace('-', '_')
        lines.append('{' + f"0x{s['sprite']}u," + initializer(bytes.fromhex(s['sprite_bytes'])) +
                     f',ps2::at1_texture_labels::CaptionStyle::{paint}' + '},')
    lines += ['};', 'constexpr ps2::at1_texture_labels::Binding at1_texture_label_binding{' + f"0x{p['global_pointer']}u," + initializer(bytes.fromhex(p['elf_sha256'])) + ',' + initializer(bytes.fromhex(digest)) + ',at1_label_sources,at1_label_guards,' + ('true' if p.get('shared_title_layout',{}).get('id') == 1 else 'false') + '};', '}']
    return '\n'.join(lines) + '\n'

def instrument(folder, output, elf, binding, binding_path=PROFILE):
    folder, output = Path(folder), Path(output)
    if output.exists() or output.is_symlink(): raise ValueError('refusing existing native label output')
    if folder.resolve().is_relative_to(output.resolve()) or output.resolve().is_relative_to(folder.resolve()): raise ValueError('native label input/output overlap')
    input_source_identity().require_current(binding)
    current = snapshot(folder, elf, binding_path)
    if current != binding: raise ValueError('native label generated input binding drift')
    p, digest = profile(binding_path)
    files = {n: (folder / n).read_bytes() for n in current['files']}
    if {n: sha(b) for n,b in files.items()} != current['files']: raise ValueError('native label input changed during copy')
    text = files[UNIT].decode()
    publish = ('namespace { [[maybe_unused]] const auto *const at1_label_boot = '
               '(ps2::at1_texture_labels::startup_binding = &at1_texture_label_binding); }\n')
    text = prefix(Path(elf).read_bytes(), p, digest) + publish + text
    # Last owner of this unit: all complete-unit validations have run on the
    # predecessor. TIM text dispatch remains in the original shared writer.
    text = instrument_hymmnos_packets(text, Path(elf).read_bytes())
    # units.hpp already declares gen::unit_0001 with the public AOT ABI.
    files[UNIT] = text.encode()
    files['unit_0005.cpp'] = (prefix(Path(elf).read_bytes(), p, digest) + files['unit_0005.cpp'].decode()).encode()
    root = Path(__file__).resolve().parents[1]
    receipt = {'format': 'at1-texture-label-unit-output-v3', 'input': current,
        'instrumenter_sha256': sha(Path(__file__).read_bytes()), 'profile_sha256': digest,
        'module_sources': {n: sha((root / n).read_bytes()) for n in ('native/at1_texture_labels.cpp','native/at1_texture_labels.hpp','native/at1_native_ui.hpp','native/at1_ui_coordinates.hpp','native/at1_ui_layout_data.hpp','native/at1_hud_source.hpp','native/at1_presented_geometry.hpp','native/at1_battle_names.hpp','native/at1_battle_commands.hpp','native/at1_map_captions.hpp','native/at1_caption_image.hpp','native/at1_result_captions.hpp','native/at1_enemy_name_captions.hpp','native/at1_pc_caption_font.hpp','native/at1_utf8.hpp')},
        'source_bindings': {'caption_draw': 'unit_0005.cpp', 'startup': 'unit_0006.cpp'}, 'source_sprites': [s['sprite'] for s in p['labels']],
        'files': {n: sha(b) for n,b in files.items()}}
    output.parent.mkdir(parents=True, exist_ok=True); output.mkdir()
    try:
        for n,b in files.items():
            with (output / n).open('xb') as f: f.write(b)
        (output / 'at1-texture-label-instrumentation.json').write_text(json.dumps(receipt, indent=2) + '\n')
    except BaseException:
        shutil.rmtree(output); raise
    return receipt

def main():
    a = argparse.ArgumentParser(description=__doc__)
    a.add_argument('operation', choices=('snapshot','apply'))
    a.add_argument('--input', type=Path, required=True); a.add_argument('--elf', type=Path, required=True)
    a.add_argument('--binding', type=Path, required=True); a.add_argument('--profile', type=Path, default=PROFILE)
    a.add_argument('--output', type=Path)
    n = a.parse_args()
    if n.operation == 'snapshot':
        with n.binding.open('x') as f: json.dump(snapshot(n.input, n.elf, n.profile), f, indent=2)
    else:
        if n.output is None: a.error('apply requires --output')
        print(json.dumps({'source_bindings': instrument(n.input, n.output, n.elf, load(n.binding), n.profile)['source_bindings']}))
if __name__ == '__main__': main()

