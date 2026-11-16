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
from instrument_text_units import inventory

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

def validate_complete_consumers(sources, elf):
    """Authenticate current canonical predecessors, not an r3 output whitelist."""
    import instrument_ui_text_units as ui
    import instrument_name_text_units as names
    source = sources['unit_0005.cpp']
    prefix = '#include "at1_name_text.hpp"\n'
    first = '    if (ps2::at1_name_text::observe(c, 0x00116588u)) return;\n'
    next_pass = '    if (ps2::at1_name_text::next_pass(c)) goto L_00117638;\n'
    if not source.startswith(prefix) or source.count(first) != 1 or source.count(next_pass) != 1:
        raise ValueError('label stage requires canonical complete name producer')
    original = source[len(prefix):].replace('L_00116588:\n'+first,'L_00116588:\n',1).replace('L_00117640:\n'+next_pass,'L_00117640:\n',1)
    # The UI native-list producer owns its own repair insertion. Import its
    # current bytes; changing that owner cannot be blessed by a fresh unit hash.
    profile = ui.active_profile()
    page = ui.system_page_binding(profile,profile.validate(elf))
    page_prefix = '#include "at1_system_menu.hpp"\n' + ui.system_page_prefix(page)
    insertion = 'L_001163E4:\n' + ui.native_list_insertion()
    if not original.startswith(page_prefix) or original.count(insertion) != 1:
        raise ValueError('label complete UI predecessor drift; regenerate from CURRENT UI producer')
    predecessor = original[len(page_prefix):].replace(insertion,'L_001163E4:\n',1)
    if sha(predecessor.encode()) not in names.REVIEWED_UNITS or page_prefix + ui.instrument_native_list(predecessor) != original:
        raise ValueError('label complete UI/name predecessor drift')
    rebuilt = prefix + original.replace('L_00116588:\n','L_00116588:\n'+first,1).replace('L_00117640:\n','L_00117640:\n'+next_pass,1)
    if rebuilt != source:
        raise ValueError('label canonical name round-trip drift')
    # This unit is pristine in the canonical preceding text/UI/name/wide/audio
    # producers. Pin the complete original dispatch, body and all other cases.
    if sha(sources['unit_0006.cpp'].encode()) != '1455e7f249d701dc09bfd907d0c158a4bf6ecf8fbe7746656a4a887282070934':
        raise ValueError('label complete original type0 consumer drift')


def validate_aot(sources, p):
    if any('at1_texture_labels::draw' in sources[n] for n in (UNIT, 'unit_0005.cpp')): raise ValueError('native labels already instrumented')
    for s in p['aot_spans']:
        text = sources[f"unit_{s['unit']}.cpp"]
        begin, end = (f"L_{int(s[k], 16):08X}:\n" for k in ('begin', 'end'))
        if text.count(begin) != 1 or text.count(end) != 1: raise ValueError('missing label AOT span')
        body = text[text.index(begin):text.index(end)]
        if sha(body.encode()) != s['sha256']: raise ValueError('native label complete AOT consumer drift: ' + s['name'])
    dispatch_guard(sources['unit_0001.cpp'], '0001', 0x10694c, 259)
    dispatch_guard(sources[UNIT], '0006', 0x118b58, 43)
    dispatch_guard(sources[UNIT], '0006', 0x118b90, 45)
    dispatch_guard(sources['unit_0005.cpp'], '0005', 0x116690, 150)

def snapshot(folder, elf, binding_path=PROFILE):
    p, digest = profile(binding_path)
    elf_reader(Path(elf).read_bytes(), p)
    files = inventory(Path(folder))
    sources = {n: (Path(folder) / n).read_text() for n in files if n.endswith('.cpp')}
    validate_complete_consumers(sources, Path(elf).read_bytes())
    validate_aot(sources, p)
    return {'format': 'at1-texture-label-unit-input-v1', 'elf_sha256': p['elf_sha256'], 'profile_sha256': digest, 'files': files}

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

def instrument_packet(source):
    begin, end = 'L_001147E8:\n', 'L_00114A28:\n'
    if source.count(begin)!=1 or source.count(end)!=1 or PACKET_INSERTION in source:
        raise ValueError('caption packet consumer missing/already instrumented')
    body=source[source.index(begin):source.index(end)]
    if sha(body.encode())!='1df2930d27dea03904d84656ae2de88a3a51adc32f9f6ccece6c31406ef61e4d':
        raise ValueError('caption original packet body drift')
    return source.replace('L_00114A04:\n','L_00114A04:\n'+PACKET_INSERTION,1)

def instrument(folder, output, elf, binding, binding_path=PROFILE):
    folder, output = Path(folder), Path(output)
    if output.exists() or output.is_symlink(): raise ValueError('refusing existing native label output')
    if folder.resolve().is_relative_to(output.resolve()) or output.resolve().is_relative_to(folder.resolve()): raise ValueError('native label input/output overlap')
    current = snapshot(folder, elf, binding_path)
    if current != binding: raise ValueError('native label generated input binding drift')
    p, digest = profile(binding_path)
    files = {n: (folder / n).read_bytes() for n in current['files']}
    if {n: sha(b) for n,b in files.items()} != current['files']: raise ValueError('native label input changed during copy')
    text = files[UNIT].decode()
    if text.count(ENTRY) != 1 or text.count(CONTINUATION) != 1: raise ValueError('native label insertion seam drift')
    text = prefix(Path(elf).read_bytes(), p, digest) + text.replace(ENTRY, ENTRY + INSERTION, 1)
    # units.hpp already declares gen::unit_0001 with the public AOT ABI.
    files[UNIT] = text.encode()
    centered = files['unit_0005.cpp'].decode()
    label = 'L_00116690:\n'
    if centered.count(label) != 1: raise ValueError('native centered label seam drift')
    files['unit_0005.cpp'] = (prefix(Path(elf).read_bytes(), p, digest) + instrument_packet(centered.replace(label, label + CENTER_INSERTION, 1))).encode()
    root = Path(__file__).resolve().parents[1]
    receipt = {'format': 'at1-texture-label-unit-output-v1', 'input': current,
        'instrumenter_sha256': sha(Path(__file__).read_bytes()), 'profile_sha256': digest,
        'module_sources': {n: sha((root / n).read_bytes()) for n in ('native/at1_texture_labels.cpp','native/at1_texture_labels.hpp','native/at1_native_ui.hpp')},
        'hooks': {'00118B58': UNIT, '00116690': 'unit_0005.cpp', '00114A04': 'unit_0005.cpp'}, 'source_sprites': [s['sprite'] for s in p['labels']],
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
