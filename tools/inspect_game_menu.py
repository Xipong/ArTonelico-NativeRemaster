#!/usr/bin/env python3
"""Inspect original menu dispatch, bounds and widgets from a read-only retail ELF.

This reports the remaining System integration work explicitly. It does not
patch the game, infer a menu from string matches, or accept an overlay as proof.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import struct

from game_source_bindings import inspect_system_menu, load_profile


def inspect(data: bytes, profile=None):
    profile = load_profile() if profile is None else profile
    image = profile.validate(data)
    evidence = profile.menu_evidence
    table = evidence['label_table']
    table_address = int(table['address'], 16)
    rows = []
    for i in range(table['rows']):
        address = table_address + i * table['stride']
        pointer, native_id = struct.unpack('<II', image.read(address, 8))
        if native_id != table['first_id'] + i:
            raise ValueError('original main-menu label IDs/layout drift')
        source = image.cstring(pointer)
        rows.append({'ordinal': i, 'native_id': native_id,
                     'source_address': f'0x{pointer:08x}', 'source_bytes': len(source),
                     'source_sha256': hashlib.sha256(source).hexdigest(),
                     'text_cp932': source[:-1].decode('cp932', errors='strict')})
    widget = evidence['widget_template']
    type_address = int(widget['address'], 16) + widget['index'] * widget['stride'] + widget['type_offset']
    render_type, = struct.unpack('<H', image.read(type_address, 2))
    if render_type != widget['expected_type']:
        raise ValueError('original main-menu widget render type drift')
    spans = []
    for span in evidence['source_spans']:
        begin, end = int(span['begin'], 16), int(span['end'], 16)
        raw = image.read(begin, end - begin)
        calls = []
        for offset in range(0, len(raw), 4):
            word, = struct.unpack_from('<I', raw, offset)
            if word >> 26 in (2, 3):
                pc = begin + offset
                target = ((pc + 4) & 0xf0000000) | ((word & 0x03ffffff) << 2)
                calls.append({'address': f'0x{pc:08x}', 'operation': 'jal' if word >> 26 == 3 else 'j',
                              'target': f'0x{target:08x}'})
        spans.append({**span, 'file_offset': image.offset(begin, end - begin),
                      'bytes': len(raw), 'sha256': hashlib.sha256(raw).hexdigest(),
                      'direct_control_transfers': calls})
    return {'format': 'at1-game-menu-evidence-v1', 'profile': profile.name,
            'profile_sha256': profile.profile_sha256, 'elf_sha256': profile.elf_sha256,
            'status': 'source_dispatch_verified_system_integration_unresolved',
            'settings_entry_installed': False,
            'verified_hooks': [hook.name for hook in profile.hooks],
            'main_menu_labels': rows,
            'widget_render_type': render_type, 'system_menu': inspect_system_menu(image, evidence),
            'source_spans': spans,
            'unresolved': list(evidence['unresolved']),
            'limitation': 'Static source inspection; no booted menu, new entry, input transition or GPU acceptance.'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--profile', type=Path, help='Version-specific source binding; default is retail SLPS-25604')
    parser.add_argument('--output', type=Path, help='New JSON report; refuses an existing destination')
    args = parser.parse_args()
    try:
        if args.elf.stat().st_size > 64 * 1024 * 1024:
            raise ValueError('ELF exceeds 64 MiB')
        report = inspect(args.elf.read_bytes(), load_profile(args.profile) if args.profile else None)
        payload = json.dumps(report, ensure_ascii=False, indent=2) + '\n'
        if args.output is None:
            print(payload, end='')
        else:
            with args.output.open('x', encoding='utf-8') as out:
                out.write(payload)
            print(json.dumps({'status': report['status'], 'settings_entry_installed': False,
                              'output': str(args.output)}, ensure_ascii=False))
    except (OSError, ValueError) as exc:
        parser.exit(1, f'menu evidence rejected: {exc}\n')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
