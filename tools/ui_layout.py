#!/usr/bin/env python3
"""Inspect, edit, validate and preview the UI controls used by the native renderer.

The JSON profile owns authoring values; generated headers are checked mirrors.
Atlas source rectangles and game admission evidence remain with their owners.
No game data, SDK, third-party Python package or running player is required.
"""
from __future__ import annotations

import argparse
import copy
import html
import json
import math
import os
from pathlib import Path
import sys
import tempfile
import textwrap

ROOT = Path(__file__).resolve().parents[1]
PROFILE = 'config/ui-layout.json'
HEADERS = ('native/at1_ui_layout_data.hpp',
           'upstream/runtime/runtime/include/at1_ui_layout_data.hpp')
MAX_BYTES = 32 * 1024
# Identity of the existing baked name rendering, not another editable profile.
BAKED_NAMES = dict(font_px=14, tracking_px=0.25, space_px=5, rim_px=1.75, outline_gray=50)
PLACEMENT = dict(anchor=('left', 'center', 'right'), offset_x=('number', -1920, 1920),
                 offset_y=('number', -1080, 1080))
FIELDS = {
    'field.encounter': PLACEMENT,
    'dialogue.advance': PLACEMENT,
    'battle.party': dict(anchor=('authored', 'right'), extra_inset_px=('int', 0, 106),
                         burst_gap_px=('int', 0, 16)),
    'battle.commands': dict(font_px=('int', 8, 24), margin_px=('number', 0, 11.25),
                            baseline_px=('number', 0, 23)),
    'battle.names': dict(font_px=('int', 8, 24), tracking_px=('number', 0, 4),
                         space_px=('number', 0.25, 24), rim_px=('number', 0, 4),
                         outline_gray=('int', 0, 255)),
    'battle.headings': dict(top_width=('int', 1, 83), top_height=('int', 1, 40),
                            bottom_width=('int', 1, 83), bottom_height=('int', 1, 40),
                            bottom_x=('int', 0, 82), bottom_y=('int', 0, 39)),
}
INFO = {
    'field.encounter': dict(title='Шкала встреч: фон, заполнение и рамка',
        units='1080-high logical canvas', consumer='upstream/runtime/runtime/include/at1_encounter_hud.hpp',
        source='upstream/runtime/runtime/include/at1_encounter_gauge.hpp'),
    'dialogue.advance': dict(title='Индикатор продолжения диалога',
        units='1080-high logical canvas', consumer='native/at1_hud_canvas.hpp',
        source='native/at1_hud_packets.hpp'),
    'battle.party': dict(title='Боевая группа HP/MP и Burst',
        units='source pixels in ordered native scene',
        consumer='upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp', source='upstream/runtime/runtime/include/at1_battle_hud.hpp'),
    'battle.commands': dict(title='Подписи команд кольца', units='source pixels; raster 4x',
        consumer='native/at1_battle_commands.hpp', source='native/at1_battle_materials.hpp',
        source_slot=[91, 23], atlas='AT_RING_MOJI', text_ids='battle.command.*'),
    'battle.names': dict(title='Имена в боевом HUD', units='source pixels; raster 4x',
        consumer='native/at1_battle_names.hpp', source='native/at1_battle_materials.hpp',
        source_slot=[64, 18], atlas='AT_BATTLE', text_ids='battle.name.*'),
    'battle.headings': dict(title='Заголовки панели боя', units='source pixels; raster 4x',
        consumer='native/at1_texture_labels.cpp', source='native/at1_battle_materials.hpp',
        source_slot=[83, 40], atlas='AT_BATTLE2', text_ids='heading.*'),
}


def section(identifier: str) -> str:
    if identifier not in FIELDS:
        raise ValueError(f'unknown editable ID: {identifier}; use list')
    if identifier in ('field.encounter', 'dialogue.advance'):
        return 'placements'
    return 'scene_groups' if identifier == 'battle.party' else 'typography'


def exact_keys(value, keys, name):
    if not isinstance(value, dict) or set(value) != set(keys):
        raise ValueError(f'{name}: expected exactly {", ".join(keys)}')


def validate(doc: dict) -> None:
    groups = ('placements', 'scene_groups', 'typography')
    exact_keys(doc, ('format', *groups), PROFILE)
    if doc['format'] != 'at1-ui-layout-v1':
        raise ValueError('unsupported UI layout format')
    for group in groups:
        exact_keys(doc[group], [key for key in FIELDS if section(key) == group], group)
        for identifier, values in doc[group].items():
            exact_keys(values, FIELDS[identifier], identifier)
            for key, domain in FIELDS[identifier].items():
                value = values[key]
                label = identifier + '.' + key
                if key == 'anchor':
                    if type(value) is not str or value not in domain:
                        raise ValueError(f'{label}: expected {", ".join(domain)}')
                    continue
                kind, low, high = domain
                if (type(value) not in (int, float) or not low <= value <= high
                        or not math.isfinite(value) or (kind == 'int' and type(value) is not int)
                        or (kind == 'number' and value * 4 != math.floor(value * 4))):
                    step = 'integer' if kind == 'int' else 'number in quarter-pixel steps'
                    raise ValueError(f'{label}: expected {step} in [{low}, {high}]')
    headings = doc['typography']['battle.headings']
    if (headings['bottom_x'] + headings['bottom_width'] > 83
            or headings['bottom_y'] + headings['bottom_height'] > 40):
        raise ValueError('battle.headings: bottom rectangle must fit the immutable 83x40 slot')
    if headings['bottom_x'] < headings['top_width'] and headings['bottom_y'] < headings['top_height']:
        raise ValueError('battle.headings: top and bottom rectangles overlap')


def unique(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError('duplicate JSON key: ' + key)
        result[key] = value
    return result


def load(path: Path) -> dict:
    with path.open('rb') as stream:
        raw = stream.read(MAX_BYTES + 1)
    if not 0 < len(raw) <= MAX_BYTES:
        raise ValueError('UI layout must be 1..32768 bytes')
    try:
        doc = json.loads(raw.decode('utf-8'), object_pairs_hook=unique)
    except RecursionError as error:
        raise ValueError('UI layout JSON is too deeply nested') from error
    validate(doc)
    return doc


def render_header(doc: dict) -> str:
    validate(doc)
    lines = ['#pragma once',
        '// Generated by tools/ui_layout.py from config/ui-layout.json. Do not edit.',
        '// Source atlas cells and authenticated game bindings are intentionally separate.',
        'namespace at1::ui_layout {',
        'enum class Anchor { left, center, right };',
        'struct Placement { Anchor anchor; double offset_x, offset_y; };']
    for identifier in ('field.encounter', 'dialogue.advance'):
        value = doc['placements'][identifier]
        lines.append('inline constexpr Placement ' + identifier.replace('.', '_') +
            '{Anchor::' + value['anchor'] + ', ' + repr(float(value['offset_x'])) +
            ', ' + repr(float(value['offset_y'])) + '};')
    value = doc['scene_groups']['battle.party']
    lines += ['enum class SceneAnchor { authored, right };',
              'struct SceneParty { SceneAnchor anchor; int extra_inset16, burst_gap16; };',
              f'inline constexpr SceneParty battle_party{{SceneAnchor::{value["anchor"]}, '
              f'{int(value["extra_inset_px"]*16)}, {int(value["burst_gap_px"]*16)}}};']
    lines += ['inline constexpr int battle_source_em = 24;',
        'struct Commands { int font_px; double margin_px, baseline_px; };']
    value = doc['typography']['battle.commands']
    lines.append(f'inline constexpr Commands battle_commands{{{value["font_px"]}, '
                 f'{float(value["margin_px"])!r}, {float(value["baseline_px"])!r}}};')
    lines.append('struct Names { int font_px; double tracking_px, space_px, rim_px; int outline_gray; };')
    value = doc['typography']['battle.names']
    lines.append(f'inline constexpr Names battle_names{{{value["font_px"]}, '
        f'{float(value["tracking_px"])!r}, {float(value["space_px"])!r}, '
        f'{float(value["rim_px"])!r}, {value["outline_gray"]}}};')
    lines.append('inline constexpr bool default_battle_names = ' +
                 ('true' if value == BAKED_NAMES else 'false') + ';')
    lines.append('struct Headings { int top_width, top_height, bottom_width, bottom_height, bottom_x, bottom_y; };')
    value = doc['typography']['battle.headings']
    lines.append('inline constexpr Headings battle_headings{' +
                 ', '.join(str(value[key]) for key in FIELDS['battle.headings']) + '};')
    return '\n'.join([*lines, '} // namespace at1::ui_layout', ''])


def check_generated(root: Path = ROOT, runtime: Path | None = None) -> None:
    expected = render_header(load(root / PROFILE)).encode()
    paths = [root / HEADERS[0], (runtime / 'runtime/include/at1_ui_layout_data.hpp'
                                if runtime is not None else root / HEADERS[1])]
    for path in paths:
        if not path.is_file() or path.is_symlink() or path.read_bytes() != expected:
            remedy = f'run python tools/ui_layout.py generate in {root}'
            if path == paths[1] and runtime is not None and path.resolve() != (root / HEADERS[1]).resolve():
                remedy += f'; then sync {root / HEADERS[0]} to {path} in the selected runtime'
            raise ValueError(f'{path}: stale UI layout; {remedy}')


def write_files(files: dict[Path, str]) -> list[str]:
    """Stage complete validated outputs before replacing any existing file."""
    staged = []
    changed = []
    try:
        for path, text in files.items():
            if any(parent.is_symlink() for parent in (path, *path.parents)):
                raise ValueError('linked authoring output refused: ' + str(path))
            data = text.encode('utf-8')
            if path.exists() and path.read_bytes() == data:
                continue
            path.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.NamedTemporaryFile(dir=path.parent, prefix='.' + path.name + '-', delete=False) as stream:
                temporary = Path(stream.name)
                staged.append((temporary, path))
                stream.write(data)
            temporary.chmod(path.stat().st_mode & 0o777 if path.exists() else 0o644)
        for temporary, path in staged:
            os.replace(temporary, path)
            changed.append(str(path))
    finally:
        for temporary, _ in staged:
            temporary.unlink(missing_ok=True)
    return changed


def generate(root: Path = ROOT) -> list[str]:
    header = render_header(load(root / PROFILE))
    return write_files({root / name: header for name in HEADERS})


def set_values(root: Path, identifier: str, assignments: list[str]) -> list[str]:
    group = section(identifier)
    doc = copy.deepcopy(load(root / PROFILE))
    seen = set()
    for assignment in assignments:
        key, equal, raw = assignment.partition('=')
        if not equal or key not in FIELDS[identifier] or key in seen:
            raise ValueError(f'{identifier}: unknown, duplicate or malformed assignment: {assignment}')
        seen.add(key)
        try:
            value = raw if key == 'anchor' else json.loads(raw)
        except ValueError as error:
            raise ValueError(f'{key}: expected a JSON number') from error
        doc[group][identifier][key] = value
    header = render_header(doc)  # validates the entire edit before any write
    return write_files({root / PROFILE: json.dumps(doc, ensure_ascii=False, indent=2) + '\n',
                        **{root / name: header for name in HEADERS}})


def catalog(doc: dict) -> list[dict]:
    result = []
    for identifier, info in INFO.items():
        row = dict(id=identifier, **info, values=doc[section(identifier)][identifier],
                   fields=FIELDS[identifier])
        if 'text_ids' in info:
            row['text_file'] = 'localization/ru-opening/battle.at1text'
        result.append(row)
    return result


def preview_svg(doc: dict, identifier: str, aspect: str) -> str:
    """Geometry only: never impersonate the game's accepted font or frame capture."""
    validate(doc)
    group = section(identifier)
    value = doc[group][identifier]
    n, d = (int(part) for part in aspect.split(':'))
    width, height = 1080 * n / d, 1080
    shapes = []
    note = 'Схема координат; не кадр игры и не предпросмотр глифов.'
    if group == 'placements':
        factor = {'left': 0, 'center': 0.5, 'right': 1}[value['anchor']]
        tx, ty = (width - 1440) * factor + value['offset_x'], value['offset_y']
        # Show the adapter's reference frame, not invented widget positions.
        shapes.append(f'<rect x="{(width-1440)/2:g}" y="0" width="1440" height="1080" '
                      'fill="none" stroke="#8394a9" stroke-dasharray="12 10"/>')
        for x in range(0, 641, 64):
            px = tx + x * 2.25
            label_x = px - 5 if x == 640 else px + 5
            align = 'end' if x == 640 else 'start'
            shapes += [f'<path d="M {px:g} {ty:g} v 1080" stroke="#3c6570"/>',
                       f'<text x="{label_x:g}" y="{ty+28:g}" text-anchor="{align}">{x}</text>']
        for y in range(0, 449, 56):
            py = ty + y * 1080 / 448
            shapes.append(f'<path d="M {tx:g} {py:g} h 1440" stroke="#3c6570"/>')
            if y:
                label_y = py - 8 if y == 448 else py + 24
                shapes.append(f'<text x="{tx+5:g}" y="{label_y:g}">{y}</text>')
        shapes.append(f'<rect x="{tx:g}" y="{ty:g}" width="1440" height="1080" '
                      'fill="none" stroke="#80e3cf" stroke-width="4"/>')
        detail = (f'{aspect} · canvas {width:g}×1080 · anchor={value["anchor"]} · '
                  f'offset=({value["offset_x"]}, {value["offset_y"]}) · '
                  f'x={tx:g}+2.25u; y={ty:g}+1080/448v')
        note += ' Числа сетки — исходные 640×448; пунктир — центральная область 4:3.'
    elif group == 'scene_groups':
        # The outer guide is the fitted scene, not an invented card rectangle.
        start = (width - 1440) / 2
        inset = value['extra_inset_px'] * 2.25
        shapes.append(f'<rect x="{start:g}" y="0" width="1440" height="1080" fill="none" stroke="#8394a9"/>')
        if n * 3 > d * 4 and value['anchor'] == 'right':
            shapes.append(f'<path d="M {width-inset:g} 0 v 1080" stroke="#80e3cf" stroke-width="4"/>')
        detail = f'{aspect} · anchor={value["anchor"]} · extra inset={value["extra_inset_px"]} · Burst gap={value["burst_gap_px"]}'
        note += ' Направляющая не включает исходный отступ карточек. Точные границы даёт полный список боевого HUD.'
    else:
        sw, sh = INFO[identifier]['source_slot']
        width, height = sw * 10, sh * 10
        shapes.append(f'<rect x="0" y="0" width="{width}" height="{height}" '
                      'fill="#1b2e3c" stroke="#80e3cf" stroke-width="3"/>')
        for x in range(0, sw + 1, 4):
            shapes.append(f'<path d="M {x*10} 0 v {height}" stroke="#324756"/>')
        for y in range(0, sh + 1, 4):
            shapes.append(f'<path d="M 0 {y*10} h {width}" stroke="#324756"/>')
        if identifier == 'battle.commands':
            margin = value['margin_px'] * 10
            shapes.append(f'<rect x="{margin:g}" y="{margin:g}" width="{width-2*margin:g}" '
                          f'height="{height-2*margin:g}" fill="none" stroke="#78baf7"/>')
            shapes.append(f'<path d="M 0 {value["baseline_px"]*10:g} h {width}" '
                          'stroke="#ffc57d" stroke-width="2"/>')
        elif identifier == 'battle.headings':
            for x, y, w, h in [(0, 0, value['top_width'], value['top_height']),
                    (value['bottom_x'], value['bottom_y'], value['bottom_width'], value['bottom_height'])]:
                shapes.append(f'<rect x="{x*10}" y="{y*10}" width="{w*10}" height="{h*10}" '
                              'fill="#78baf7" fill-opacity=".12" stroke="#78baf7" stroke-width="2"/>')
        else:
            shapes.append(f'<path d="M {width/2:g} 0 v {height} M 0 {height/2:g} h {width}" '
                          'stroke="#ffc57d" stroke-width="2"/>')
        detail = f'Неизменяемая ячейка {sw}×{sh} source px · сетка 4 px · ' + json.dumps(value, ensure_ascii=False)
        note += ' Проверка вмещения текста выполняется нативным потребителем.'
    title = html.escape(identifier + ' · ' + INFO[identifier]['title'])
    # Text is outside the exact coordinate viewport. Long metadata wraps in SVG tspans.
    limit = max(24, int((width - 40) / 13))
    chunks = textwrap.wrap(detail, width=limit, break_long_words=False, break_on_hyphens=False)
    caption = ''.join(f'<tspan x="20" dy="24">{html.escape(line)}</tspan>' for line in chunks)
    note_limit = max(24, int((width - 40) / 9))
    notes = textwrap.wrap(note, width=note_limit, break_long_words=False, break_on_hyphens=False)
    note_spans = ''.join(f'<tspan x="20" dy="20">{html.escape(line)}</tspan>' for line in notes)
    footer = 145 + 24 * len(chunks) + 20 * len(notes)
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="-12 -80 {width+24:g} {height+footer:g}" '
        f'role="img" aria-label="{title}"><title>{title}</title>'
        '<style>text{font:20px monospace;fill:#d6e5ef}</style>'
        f'<rect x="-12" y="-80" width="{width+24:g}" height="{height+footer:g}" fill="#111c28"/>'
        f'<text x="0" y="-34">{title}</text><svg x="0" y="0" width="{width:g}" height="{height:g}" '
        f'viewBox="0 0 {width:g} {height:g}" overflow="hidden">' + ''.join(shapes) + '</svg>'
        f'<text x="20" y="{height+12:g}">{caption}</text>'
        f'<text x="20" y="{height+42+24*len(chunks):g}" style="font-size:14px">{note_spans}</text></svg>\n')


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT, help='project checkout (default: this script\'s project)')
    sub = parser.add_subparsers(dest='command', required=True)
    listing = sub.add_parser('list', help='list actual editable owners, consumers and units')
    listing.add_argument('--json', action='store_true')
    show = sub.add_parser('show', help='show one owner and its allowed fields')
    show.add_argument('id', choices=tuple(FIELDS))
    edit = sub.add_parser('set', help='edit named fields and regenerate both headers')
    edit.add_argument('id', choices=tuple(FIELDS))
    edit.add_argument('assignments', nargs='+', metavar='FIELD=VALUE')
    sub.add_parser('validate', help='validate profile and reject stale generated headers')
    sub.add_parser('generate', help='regenerate both headers after editing the JSON directly')
    preview = sub.add_parser('preview', help='write an SVG geometry grid; no game assets or substitute font')
    preview.add_argument('--id', required=True, choices=tuple(FIELDS))
    preview.add_argument('--aspect', choices=('4:3', '16:10', '16:9', '21:9'), default='16:9')
    preview.add_argument('--output', type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        root = args.root.resolve(strict=True)
        doc = load(root / PROFILE)
        if args.command in ('list', 'show'):
            rows = catalog(doc)
            if args.command == 'show':
                print(json.dumps(next(row for row in rows if row['id'] == args.id), ensure_ascii=False, indent=2))
            elif args.json:
                print(json.dumps(rows, ensure_ascii=False, indent=2))
            else:
                for row in rows:
                    print(f'{row["id"]}: {row["title"]} [{row["units"]}]')
                print('Atlas cells / battle party placement: source-owned; see docs/ui/ui-authoring.md.')
        elif args.command == 'validate':
            check_generated(root)
            print('UI layout and both runtime headers are current.')
        elif args.command in ('set', 'generate'):
            changed = (set_values(root, args.id, args.assignments) if args.command == 'set' else generate(root))
            print(json.dumps(dict(changed=changed, next='Rebuild the normal PLAYER to apply layout/typography.'), indent=2))
        elif args.command == 'preview':
            if args.output.suffix.lower() != '.svg':
                raise ValueError('preview output must end in .svg')
            write_files({args.output: preview_svg(doc, args.id, args.aspect)})
            print(str(args.output))
    except (OSError, ValueError) as error:
        parser.exit(2, str(error) + '\n')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
