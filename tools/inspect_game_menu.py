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

from game_source_bindings import load_profile


def _system_menu(image, evidence):
    """Decode only the bound R5900 instruction forms, not an inferred menu API."""
    system = evidence['system_menu']
    sites = {site['name']: site for site in system['instruction_sites']}

    def site(name):
        if name not in sites:
            raise ValueError('missing System instruction binding: ' + name)
        return int(sites[name]['address'], 16), int(sites[name]['word'], 16)

    def immediate(name, opcode, rs, rt, signed=False):
        _, word = site(name)
        if (word >> 26, word >> 21 & 31, word >> 16 & 31) != (opcode, rs, rt):
            raise ValueError('unsupported System instruction form: ' + name)
        value = word & 0xffff
        return value - 0x10000 if signed and value & 0x8000 else value

    def call(name):
        pc, word = site(name)
        if word >> 26 != 3:
            raise ValueError('System call is not JAL: ' + name)
        return ((pc + 4) & 0xf0000000) | ((word & 0x03ffffff) << 2)

    table = evidence['label_table']
    dispatch = image.u32(int(system['dispatch_table'], 16)
                         + (system['action_id'] - table['first_id']) * 4)
    if dispatch != site('dispatch_call')[0] or call('dispatch_call') != site('wrapper_frame')[0]:
        raise ValueError('System action dispatch binding drift')
    spans = {span['name']: span for span in evidence['source_spans']}
    functions = {}
    for name, span_name in (('init_call', 'system_initializer'), ('enter_call', 'system_enter'),
                           ('update_call', 'system_update'), ('draw_call', 'system_draw'),
                           ('leave_call', 'system_leave')):
        target = call(name)
        if span_name not in spans or target != int(spans[span_name]['begin'], 16):
            raise ValueError('System function source span drift: ' + name)
        functions[name.removesuffix('_call')] = f'0x{target:08x}'

    row_count = immediate('selector_rows', 9, 0, 6)
    if not 0 < row_count <= 256 or row_count != immediate('update_bounds', 11, 14, 15) \
            or row_count != immediate('highlight_bounds', 10, 13, 15):
        raise ValueError('System selector/update/highlight row bounds disagree')
    stride = immediate('widget_draw_stride', 9, 16, 16)
    if stride != 48 or stride != immediate('highlight_stride', 9, 0, 9):
        raise ValueError('System widget strides disagree')
    if site('widget_draw_terminator')[1] >> 16 != 0x11e0:
        raise ValueError('System widget traversal lacks the bound null-descriptor exit')
    template = (immediate('template_high', 15, 0, 5) << 16) \
        + immediate('template_low', 9, 5, 5, signed=True)
    widget_count = 0
    for widget_count in range(257):
        if image.u32(template + widget_count * stride) == 0:
            break
        if widget_count == 256:
            raise ValueError('System widget template has no bounded terminator')
        image.read(template + widget_count * stride, stride)
    widget_bytes = image.read(template, (widget_count + 1) * stride)
    update_begin = int(spans['system_update']['begin'], 16)
    update_end = int(spans['system_update']['end'], 16)
    cases = []
    for i in range(row_count):
        target = image.u32(int(system['row_dispatch_table'], 16) + i * 4)
        selection = image.u32(int(system['highlight_widgets']['selection'], 16) + i * 4)
        arrows = image.u32(int(system['highlight_widgets']['arrows'], 16) + i * 4)
        if target % 4 or not update_begin <= target < update_end:
            raise ValueError('System row dispatch leaves the bound update function')
        if not 0 <= selection < widget_count or not 0 <= arrows < widget_count - 1:
            raise ValueError('System highlight index exceeds the widget template')
        cases.append({'row': i, 'update_case': f'0x{target:08x}',
                      'selection_widget': selection, 'arrow_widgets': [arrows, arrows + 1]})
    owner_frame = -immediate('wrapper_frame', 9, 29, 29, signed=True)
    selector_offset = immediate('selector_base', 9, 16, 4)
    index_offset = immediate('selected_index', 33, 16, 14)
    if not 0 < selector_offset < index_offset < owner_frame:
        raise ValueError('System selector does not fit its stack owner')
    cancel_result = immediate('cancel_result', 9, 0, 18)
    pc, branch = site('cancel_branch')
    if branch >> 16 != 0x1052:
        raise ValueError('System cancel branch no longer compares selector result')
    displacement = branch & 0xffff
    if displacement & 0x8000:
        displacement -= 0x10000
    if pc + 4 + displacement * 4 != site('leave_call')[0]:
        raise ValueError('System cancel branch no longer reaches cleanup')
    settings_base = (immediate('settings_base_high', 15, 0, 15) << 16) \
        + immediate('settings_base_low', 9, 15, 13, signed=True)
    return {'action_id': system['action_id'], 'dispatch': f'0x{dispatch:08x}',
            'wrapper': f"0x{site('wrapper_frame')[0]:08x}", 'functions': functions,
            'owner_stack_bytes': owner_frame, 'selector_offset': selector_offset,
            'selected_index_offset': index_offset, 'columns': immediate('selector_columns', 9, 0, 5),
            'rows': row_count, 'selector_initializer': f"0x{call('selector_init'):08x}",
            'selector_update': f"0x{call('selector_update'):08x}",
            'cancel_result': cancel_result, 'settings_base': f'0x{settings_base:08x}',
            'widget_template': {'address': f'0x{template:08x}', 'stride': stride,
                                'records_before_terminator': widget_count,
                                'sha256_including_terminator': hashlib.sha256(widget_bytes).hexdigest(),
                                'origin': [immediate('template_x', 9, 0, 6, signed=True),
                                           immediate('template_y', 9, 0, 7, signed=True)]},
            'row_bindings': cases}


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
            'widget_render_type': render_type, 'system_menu': _system_menu(image, evidence),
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
