#!/usr/bin/env python3
"""Compose baked-label/native-UI interception on reviewed original type0 AOT.

Input is read-only, fresh disjoint output only. Keeps the real 116588 frame,
original DMA flush/resume and 118b90 epilogue; no dispatcher/GS packet rewriting.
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

PACKET_INSERTION = '    ps2::at1_texture_labels::draw_packet(c, at1_texture_label_binding);\n'
UNIT = 'unit_0006.cpp' 
ENTRY, CONTINUATION = 'L_00118B58:\n', 'L_00118B90:\n'
INSERTION = '''    { const int native = ps2::at1_texture_labels::draw(c, at1_texture_label_binding, 0x00118B58u);
      if (native == 2) goto L_00118B90;
      if (native == 1) {
        c.r[4].d[0] = c.r[23].d[0];
        c.r[31].sd[0] = static_cast<std::int32_t>(0x00118B58u);
        if (depth < kMaxDepth) unit_0001(c, 259u, depth + 1u);
        else { c.pc = 0x0010694Cu; return; }
        if (c.pc != 0x00118B58u) [[unlikely]] return;
        goto L_00118B58;
      }
    }
'''

CENTER_INSERTION = """    { const int native = ps2::at1_texture_labels::draw(c, at1_texture_label_binding, 0x00116690u);
      if (native == 2) { [[clang::musttail]] return unit_0006(c, 45u, depth); }
      if (native == 1) {
        c.r[4].d[0] = c.r[23].d[0];
        c.r[31].sd[0] = static_cast<std::int32_t>(0x00116690u);
        if (depth < kMaxDepth) unit_0001(c, 259u, depth + 1u);
        else { c.pc = 0x0010694Cu; return; }
        if (c.pc != 0x00116690u) [[unlikely]] return;
        goto L_00116690;
      }
    }
"""

def sha(b): return hashlib.sha256(b).hexdigest()

def dispatch_guard(source, unit, pc, entry):
    marker = f'case {entry}u: goto L_{pc:08X};'
    m = re.search(r'const std::uint16_t entries_' + unit + r'\[4096\] = \{(.*?)\n\};', source, re.S)
    entries = [int(n) for n in re.findall(r'\d+', m.group(1))] if m else []
    if source.count(marker) != 1 or len(entries) != 4096 or entries[(pc - 0x100000 - int(unit, 16) * 0x4000) // 4] != entry:
        raise ValueError('label real AOT flush/resume dispatch drift')

def name_list_original(source, elf):
    """Recover a pinned original through exact current name/UI/desktop owners."""
    import instrument_ui_text_units as ui
    import instrument_name_text_units as names
    original = names.consumer_original(source)
    # The UI native-list producer owns its own repair insertion. Import its
    # current bytes; changing that owner cannot be blessed by a fresh unit hash.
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
    if sha(wide.composition_original('unit_0006.cpp',sources['unit_0006.cpp']).encode()) != '1455e7f249d701dc09bfd907d0c158a4bf6ecf8fbe7746656a4a887282070934':
        raise ValueError('label complete original type0 consumer drift')
    return raw


def validate_packet_original(raw):
    # This is the existing ORIGINAL packet pin used by the UI owner, not a
    # newly accepted output hash. The caller must first inverse/replay the
    # complete name/UI/desktop unit; its original full-unit pin also remains.
    begin, end = 'L_001147E8:\n', 'L_00114A28:\n'
    if raw.count(begin)!=1 or raw.count(end)!=1 or sha(raw[raw.index(begin):raw.index(end)].encode()) != 'a5692f1b0b809a0dd764889fb0e979dc41e356ff51f6926f4d03c2d531fd7912':
        raise ValueError('caption original packet body drift')


def packet_validation_body(source):
    """Recover the pinned legacy packet without rewriting emitted UI/wide hooks."""
    begin, end = 'L_001147E8:\n', 'L_00114A28:\n'
    body = source[source.index(begin):source.index(end)]
    if sha(body.encode()) == '1df2930d27dea03904d84656ae2de88a3a51adc32f9f6ccece6c31406ef61e4d':
        return body
    import instrument_ui_text_units as ui
    import instrument_widescreen_units as wide
    predecessor = ui.native_list_original(source)  # Exact four-hook inverse/replay.
    predecessor = wide.portrait_validation_source(predecessor)
    body = predecessor[predecessor.index(begin):predecessor.index(end)]
    if wide.GAUGE_PACKET_CALL in body:
        body = wide.encounter_packet_stage(body,inverse=True)
    for pc, unit, lo, hi, base, offset, expression in wide.VALUE_SITES:
        if (unit, lo, hi) != ('0005', 0x1147e8, 0x114a28):
            continue
        store = f'    st64((c.r[{base}].w[0] + {offset}u), c.r[14].d[0]);\n'
        legacy = store.replace('c.r[14].d[0]', wide.SESSION + '.panel_xyz(c.r[17].w[0], c.r[14].d[0])')
        current = wide.hud_value_store(store, expression, base, offset)
        variants = (legacy, current, current.replace('.party_panel_xyz(', '.category_panel_xyz('))
        if sum(body.count(v) for v in variants) != 1:
            raise ValueError('caption exact wide packet producer drift')
        if observation := wide.BATTLE_SPRITE_STORES.get(pc):
            for variant in variants[1:]:
                body = body.replace(variant + observation, variant, 1)
        for variant in variants:
            body = body.replace(variant, legacy, 1)
    return body


def flush_validation_source(source):
    """Validation view only; the resource-owned HSE callbacks stay in output."""
    if 'at1_hse_pose_transfer::FlushSite' in source:
        import instrument_hse_dma_units as dma
        source=dma.shadow_flush_original(source)
    if 'at1_hse_dma_hooks' not in source:
        return source
    import instrument_hse_dma_units as dma
    # This owner pins the original flush body and replays both begin/complete
    # insertions exactly. Presence of a header or callback alone grants nothing.
    return dma.inverse(source, 'unit_0001.cpp')


def validate_aot(sources, p, elf):
    if any('at1_texture_labels::draw' in sources[n] for n in (UNIT, 'unit_0005.cpp')): raise ValueError('native labels already instrumented')
    raw = validate_complete_consumers(sources, elf)
    original_flush = flush_validation_source(sources['unit_0001.cpp'])
    for s in p['aot_spans']:
        if s['name'] == 'widget_decoder':
            # The existing profile pins this original span plus the original
            # name observer. The complete current name/UI/wide unit has already
            # been authenticated and replayed above; this is only its pin view.
            from instrument_name_text_units import OBSERVE
            entry = 'L_00116588:\n'
            text = raw.replace(entry, entry + OBSERVE, 1)
        else:
            text = original_flush if s['unit'] == '0001' else sources[f"unit_{s['unit']}.cpp"]
        begin, end = (f"L_{int(s[k], 16):08X}:\n" for k in ('begin', 'end'))
        if text.count(begin) != 1 or text.count(end) != 1: raise ValueError('missing label AOT span')
        body = text[text.index(begin):text.index(end)]
        if s['name'] == 'type0':
            import instrument_widescreen_units as wide
            if wide.GAUGE_TYPE0_CALL in body:
                body = wide.encounter_type0_stage(body,inverse=True)

        if s['name'] == 'sprite_packet':
            if (s['unit'], begin, end) != ('0005', 'L_001147E8:\n', 'L_00114A28:\n'):
                raise ValueError('caption original packet span drift')
            # Authenticate the complete current producer chain and the raw
            # packet, then retain the historical profile pin on its exact
            # wide/UI validation view. Neither view changes emitted source.
            validate_packet_original(raw)
            body = packet_validation_body(text)
        if sha(body.encode()) != s['sha256']: raise ValueError('native label complete AOT consumer drift: ' + s['name'])
    dispatch_guard(sources['unit_0001.cpp'], '0001', 0x10694c, 259)
    dispatch_guard(sources[UNIT], '0006', 0x118b58, 43)
    dispatch_guard(sources[UNIT], '0006', 0x118b90, 45)
    dispatch_guard(sources['unit_0005.cpp'], '0005', 0x116690, 150)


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
        lines.append('{' + f"0x{s['sprite']}u," + initializer(bytes.fromhex(s['sprite_bytes'])) + '},')
    lines += ['};', 'constexpr ps2::at1_texture_labels::Binding at1_texture_label_binding{' + f"0x{p['global_pointer']}u," + initializer(bytes.fromhex(p['elf_sha256'])) + ',' + initializer(bytes.fromhex(digest)) + ',at1_label_sources,at1_label_guards,' + ('true' if p.get('shared_title_layout',{}).get('id') == 1 else 'false') + '};', '}']
    return '\n'.join(lines) + '\n'

def instrument_packet(source, elf=None):
    begin, end = 'L_001147E8:\n', 'L_00114A28:\n'
    if source.count(begin)!=1 or source.count(end)!=1 or PACKET_INSERTION in source:
        raise ValueError('caption packet consumer missing/already instrumented')
    body=packet_validation_body(source)
    if sha(body.encode())!='1df2930d27dea03904d84656ae2de88a3a51adc32f9f6ccece6c31406ef61e4d':
        raise ValueError('caption original packet body drift')
    if elf is not None:
        # Keep the leaf packet contract for current wide/UI and historical
        # fixtures; the full pipeline additionally authenticates every owner
        # of the name/UI/desktop unit against its original and ELF binding.
        validate_packet_original(name_list_original(source, elf))
    return source.replace('L_00114A04:\n','L_00114A04:\n'+PACKET_INSERTION,1)

LIFETIME_HASHES = {1075392: '6c7448e7e5a6727f009d2df2b70a54d28125825fe27cb7ea3bad0e64f0e1838f', 1075724: '0e570172c8f8db47394c32bf9d88f8fca2e16eaeb04285d2bc6c56fa38f1f2ed'}
LIFETIME_HASHES[0x106b6c] = 'e35630aa404768c4971702582e706d3f874a589986bc98e0040e43dc7276f391'
LIFETIME_HASHES[0x106320] = '7923e8d68db8698b49898f395863ef76f7d767c145f174f94911c131db510d0a'
FLUSH_PREFIX = ('#include "at1_native_packets.hpp"\n'
                 '#include "at1_qmap_atlas.hpp"\n'
                 '#include "ps2/system.hpp"\n')
FLUSH_INSERTION = ('    at1::native_packets::discard_pending();\n'
                   '    ps2::at1_qmap_atlas::discard_pending();\n')
QMAP_DMA_ARM = '    ps2::at1_qmap_atlas::arm(c.r[16].w[0], c.r[6].w[0]);\n'
QMAP_DMA_RETURNS = (0x1069cc, 0x106a90, 0x106bf0)
QMAP_EMPTY_FRONTIERS = (0x106a4c, 0x106bac)

def qmap_empty_call(pc):
    return f'    ps2::at1_qmap_atlas::finish_empty(c, 0x{pc:08X}u, ps2::g_options.widescreen);\n'

def qmap_dma_call(return_pc):
    return f'    {{ c.r[31].sd[0] = static_cast<std::int32_t>(0x{return_pc:08X}u); set32(c.r[5], ld32((c.r[14].w[0])));'

def inverse_flush(source, *, private_side_probe=False):
    source = source.removeprefix(FLUSH_PREFIX).replace(FLUSH_INSERTION, '').replace(QMAP_DMA_ARM, '')
    for pc in QMAP_EMPTY_FRONTIERS:
        call = qmap_empty_call(pc)
        seam = f'L_{pc:08X}:\n' + call
        if private_side_probe:
            if source.count(call)!=1 or source.count(seam)!=1:
                raise ValueError('Qmap empty-flush inverse seam drift')
            source = source.replace(seam, f'L_{pc:08X}:\n', 1)
        elif call in source:
            raise ValueError('private Qmap empty-flush hook in production writer')
    return source

def instrument_flush(source, *, private_side_probe=False):
    begin,end='L_0010694C:\n','L_00106A0C:\n'
    if source.count(begin)!=1 or source.count(end)!=1 or FLUSH_INSERTION in source:
        raise ValueError('caption flush owner missing/already instrumented')
    validated = flush_validation_source(source)
    body=validated[validated.index(begin):validated.index(end)]
    if sha(body.encode())!='05ed51bdc2c573ae2f01b4d99d0262984b61fde7269e15463cc82df4512761be':
        raise ValueError('caption original flush owner drift')
    for first,last in ((0x1068c0,0x10694c),(0x106a0c,0x106ac8),(0x106b6c,0x106bf4),(0x106320,0x106348)):
        a,b=f'L_{first:08X}:\n',f'L_{last:08X}:\n'
        if validated.count(a)!=1 or validated.count(b)!=1 or sha(validated[validated.index(a):validated.index(b)].encode())!=LIFETIME_HASHES[first]:
            raise ValueError('caption reset/alternate flush owner drift')
    # Both alternate flushes share a terminal join after DMA and the
    # zero-count / skipped branches. The 106b6c entry still owns pending
    # scratch bytes until its original call at 106be8 returns at 106bf0.
    for pc in (0x106320,0x1068c0,0x1069d0,0x106a90,0x106bf4):
        label=f'L_{pc:08X}:\n';source=source.replace(label,label+FLUSH_INSERTION,1)
    # AOT still calls the original sender and owns all its DMA effects. Arm
    # only immediately before the three checked SDK calls; never on entry
    # to a function that may skip or reset its bank without submitting it.
    for pc in QMAP_DMA_RETURNS:
        seam=qmap_dma_call(pc)
        if source.count(seam)!=1:
            raise ValueError('Qmap scratch DMA call drift')
        source=source.replace(seam,QMAP_DMA_ARM+seam,1)
    # A production wide quad emits real bytes; zero-count tails have no
    # separate geometry to publish. Preserve the historical zero-prefix
    # route only in the independent retail transport fixture.
    if private_side_probe:
        for pc in QMAP_EMPTY_FRONTIERS:
            label=f'L_{pc:08X}:\n'
            if source.count(label)!=1:
                raise ValueError('Qmap empty-flush frontier drift')
            source=source.replace(label,label+qmap_empty_call(pc),1)
    return FLUSH_PREFIX+source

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
    if text.count(ENTRY) != 1 or text.count(CONTINUATION) != 1: raise ValueError('native label insertion seam drift')
    publish = ('namespace { [[maybe_unused]] const auto *const at1_label_boot = '
               '(ps2::at1_texture_labels::startup_binding = &at1_texture_label_binding); }\n')
    text = prefix(Path(elf).read_bytes(), p, digest) + publish + text.replace(ENTRY, ENTRY + INSERTION, 1)
    # Last owner of this unit: all complete-unit validations have run on the
    # predecessor. TIM text dispatch remains in the original shared writer.
    text = instrument_hymmnos_packets(text, Path(elf).read_bytes())
    # units.hpp already declares gen::unit_0001 with the public AOT ABI.
    files[UNIT] = text.encode()
    centered = files['unit_0005.cpp'].decode()
    label = 'L_00116690:\n'
    if centered.count(label) != 1: raise ValueError('native centered label seam drift')
    centered = instrument_packet(centered, Path(elf).read_bytes())
    files['unit_0005.cpp'] = (prefix(Path(elf).read_bytes(), p, digest) + centered.replace(label, label + CENTER_INSERTION, 1)).encode()
    files['unit_0001.cpp'] = instrument_flush(files['unit_0001.cpp'].decode()).encode()
    root = Path(__file__).resolve().parents[1]
    receipt = {'format': 'at1-texture-label-unit-output-v2', 'input': current,
        'instrumenter_sha256': sha(Path(__file__).read_bytes()), 'profile_sha256': digest,
        'module_sources': {n: sha((root / n).read_bytes()) for n in ('native/at1_texture_labels.cpp','native/at1_texture_labels.hpp','native/at1_native_ui.hpp','native/at1_ui_coordinates.hpp','native/at1_ui_layout_data.hpp','native/at1_native_packets.hpp','native/at1_hud_packets.hpp','native/at1_caption_transport.hpp','native/at1_battle_names.hpp','native/at1_battle_commands.hpp','native/at1_rodin_pc_font.hpp','native/at1_utf8.hpp')},
        'hooks': {'00118B58': UNIT, '00116690': 'unit_0005.cpp', '00114A04': 'unit_0005.cpp', '001069D0': 'unit_0001.cpp', '001068C0': 'unit_0001.cpp', '00106A90': 'unit_0001.cpp', '00106BF4': 'unit_0001.cpp', '00106320': 'unit_0001.cpp', '00106A4C': 'unit_0001.cpp', '00106BAC': 'unit_0001.cpp'}, 'source_sprites': [s['sprite'] for s in p['labels']],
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
        print(json.dumps({'hooks': instrument(n.input, n.output, n.elf, load(n.binding), n.profile)['hooks']}))
if __name__ == '__main__': main()

