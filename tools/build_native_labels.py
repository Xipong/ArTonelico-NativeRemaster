#!/usr/bin/env python3
"""Compile EXISTING bitmap-authoring recipes to source-bound native UI labels.

No second translation catalog: identity=(asset id, ja, rect); display=render or
ru. Read retail sources only. Unknown/partial sprites are never inferred.
"""
from __future__ import annotations
import argparse
import hashlib
from io import BytesIO
import json
from pathlib import Path
import re
import shutil
import struct
import tempfile
import zlib
import artonelico_resources as ar
from game_source_bindings import ElfImage

PROFILE = Path(__file__).resolve().parents[1] / 'config/game-bindings/slps-25604-texture-labels.json'
MAGIC = b'AT1LBL3\0'
HEADER = struct.Struct('<8s32s32sII')
MAX_PACKAGE_BYTES = 512 << 10
FONT_FILE = PROFILE.parents[2] / 'localization/ru-opening/typeface/DaysOne-Regular.ttf'
FONT_SHA = '7b5a0e6d88696e43e95f6320613908e53d36ad854b4a18e4a1b8d1c19fdbf1fe'
PRESET = 'menu-gradient'
MENU_MIN_INK_WIDTH_PERCENT = 70
# Tracking and effect inset use 4x source pixels. The reserved inset and
# width fitting are the same in native/at1_texture_labels.cpp.
CAPTION_ROLES = {
    'menu': (8, 16, True),
    'status-gradient': (8, 10, True),
    'status-neutral': (8, 9, True),
    'tint-mask': (8, 9, True),
    'system-option': (4, 13, True),
    'save-empty': (28, 0, False),
    'formation': (8, 12, True),
    'shop-category': (6, 8, True),
    'shop-page': (5, 4, True),
    'song-page': (5, 4, True),
    'song-level': (4, 6, True),
    'song-total': (4, 6, True),
    'battle-total': (4, 6, True),
}
# These source sheets contain captions now produced by native owners. Match
# the source member so all storage-format variants disappear from delivery.
NATIVE_CAPTION_SHEETS = frozenset({
    'res/TIM/status/MENU_MOJI.tm2.lzr',
    'res/TIM/status/MENU_MOJI2.tm2.lzr',
    'res/TIM/status/MENU_MOJI3.tm2.lzr',
    'res/TIM/status/AT_MOJI.tm2.lzr',
    'res/TIM/status/STATUS_MOJI.tm2.lzr',
    'res/TIM/status/TAIRETU2.tm2.lzr',
    'res/TIM/shop/CATEGORYICON.tm2.lzr',
    'res/TIM/config/AT_CONFIG_MOJI.tm2.lzr',
    'res/TIM/save/AT_SAVE.tm2.lzr',
    'res/TIM/battle/AT_RING_MOJI.tm2.lzr',
    'res/TIM/battle/AT_BATTLE.tm2.lzr',
    'res/TIM/battle/AT_BATTLE2.tm2.lzr',
    'res/TIM/battle/CON_MOJI4.TIM.lzr',
    # RESULT_MOJI1/PARTS1 stay: native party and recovery captions do not
    # cover the rest of the result screen. Removing their locale variants
    # reverts still-bitmap labels to the retail texture.
    *(f'res/TIM/battle/ENEMYNAME{i}.tm2.lzr' for i in range(1,6)),
    'res/TIM/map/TOWNMAP2.tm2.lzr',
    'res/TIM/wm_window/WM_PLACE1_1.tm2.lzr',
    'res/TIM/wm_window/WM_PLACE1_2.tm2.lzr',
    'res/TIM/wm_window/WM_PLACE2_1.tm2.lzr',
    'res/TIM/wm_window/WM_PLACE2_2.tm2.lzr',
    'res/TIM/title/AT_TITLE_MOJI1.tim.lzr',
    'res/TIM/title/AT_TITLE_MOJI2.tim.lzr',
    *(f'res/TIM/chara_name/AT_NAME{i:02}.tim.lzr' for i in range(1,10)),
})
# The 80 retail texture registries rooted at 56E148 omit both members.
# 19ECFC can load a texture by FP index, but none of its 770 field records
# at 835F80 selects the battle.fp index 496. These are unused retail inputs.
UNUSED_TEXTURE_ELF = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
UNUSED_TEXTURE_MEMBERS = {
    'res/TIM/battle/A7_RESULT2.tm2.lzr': (7, 'c6621a4787311f0178ebbfb0c458d9e45fe3686f79793e7c54cf450183f9edc3'),
    'res/TIM/battle/A7_RESULT3.tm2.lzr': (8, 'f5a8de8c117a4e9f722b62032950d7c332b543e8e07ba9c341a1962a8299062c'),
}
SCALARS = [*range(32, 127), 0x401, *range(0x410, 0x450), 0x451, 0x2116]
CAPTION_ROW = struct.Struct('<III6iI')  # preset, layout, sprite, em/minimum/align/pad/width/height, text length
SUPPORTED_REGION_FIELDS = {'ja', 'ru', 'rect', 'render', 'ui_form_note', 'font_size',
    'minimum_font_size', 'align', 'padding', 'native_preset', 'native_layout'}

def sha(data):
    return hashlib.sha256(data).hexdigest()

def decode(raw):
    def unique(pairs):
        result = {}
        for k, v in pairs:
            if k in result: raise ValueError('duplicate JSON key: ' + k)
            result[k] = v
        return result
    if len(raw) > 2 << 20: raise ValueError('label JSON too large')
    return json.loads(raw.decode('utf-8'), object_pairs_hook=unique)


def load(path):
    return decode(Path(path).read_bytes())


def profile(path=PROFILE):
    raw = Path(path).read_bytes()
    p = decode(raw)
    if p['format'] != 'at1-texture-label-binding-v1': raise ValueError('binding format')
    if any(row.get('paint', 'menu') not in CAPTION_ROLES for row in p['labels']):
        raise ValueError('unknown native caption paint role')
    if any(type(row.get('resident_ink', False)) is not bool for row in p['labels']):
        raise ValueError('native caption resident ink must be a boolean')
    for row in p['labels']:
        sibling_anchor(row)
        top = row.get('preserve_top', 0)
        if 'preserve_top' in row:
            width, height = row['size']
            integer(top, 1, height-1, 'preserved rows')
            u, v = row['uv'][:2]
            if not row.get('resident_ink') or row['rect'] != [u, v+top, width, height-top]:
                raise ValueError('native System caption band drift')
    return p, sha(raw)

def sibling_anchor(source):
    anchor = source.get('sibling_anchor')
    if 'sibling_anchor' not in source:
        return None
    if not isinstance(anchor, dict) or set(anchor) != {'owner', 'width', 'gap'} or anchor['owner'] != 'item_sheet_counter':
        raise ValueError('unknown native caption sibling anchor')
    return (anchor['owner'], integer(anchor['width'], 1, 432, 'anchor width'),
            integer(anchor['gap'], 0, 16, 'sibling gap'))

def elf_reader(data, p):
    if sha(data) != p['elf_sha256']: raise ValueError('texture label ELF binding drift')
    read = ElfImage(data).read
    for s in p['source_spans']:
        if sha(read(int(s['begin'], 16), s['size'])) != s['sha256']:
            raise ValueError('label source body drift: ' + s['name'])
    for row in p['labels']:
        if read(int(row['sprite'], 16), 20).hex() != row['sprite_bytes']:
            raise ValueError('label sprite drift')
    return read


def initializer(raw):
    return '{' + ','.join(str(n) for n in raw) + '}'

def binding_header(elf, p, digest):
    read = elf_reader(elf, p)
    lines = ['#pragma once', '#include "at1_texture_labels.hpp"', 'namespace ps2::label_binding {']
    guards = []
    for i, span in enumerate(p['source_spans']):
        a = int(span['begin'], 16); raw = read(a, span['size'])
        lines.append(f'inline constexpr std::uint8_t at1_label_guard_{i}[] = {initializer(raw)};')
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
        lines.append(f'inline constexpr std::uint8_t at1_label_guard_{j}[] = {initializer(read(a, count))};')
        guards.append((a, f'at1_label_guard_{j}'))
    lines.append('inline constexpr ps2::at1_texture_labels::Guard at1_label_guards[] = {' + ','.join(f'{{0x{a:08x}u,{name}}}' for a,name in guards) + '};')
    lines.append('inline constexpr ps2::at1_texture_labels::Source at1_label_sources[] = {')
    for s in p['labels']:
        paint = s.get('paint', 'menu').replace('-', '_')
        resident_ink = 'true' if s.get('resident_ink', False) else 'false'
        anchor = sibling_anchor(s)
        native_anchor = ',{}' if not anchor else (
            f',{{ps2::at1_texture_labels::SiblingOwner::{anchor[0]},{anchor[1]},{anchor[2]}}}')
        lines.append('{' + f"0x{s['sprite']}u," + initializer(bytes.fromhex(s['sprite_bytes'])) +
                     f',ps2::at1_texture_labels::CaptionStyle::{paint},{resident_ink}' + native_anchor +
                     f",{s.get('preserve_top', 0)}" + '},')
    lines += ['};', 'inline constexpr ps2::at1_texture_labels::Binding at1_texture_label_binding{' + f"0x{p['global_pointer']}u," + initializer(bytes.fromhex(p['elf_sha256'])) + ',' + initializer(bytes.fromhex(digest)) + ',at1_label_sources,at1_label_guards,' + ('true' if p.get('shared_title_layout',{}).get('id') == 1 else 'false') + '};', '}', 'using ps2::label_binding::at1_texture_label_binding;']
    return '\n'.join(lines) + '\n'

def integer(v, lo, hi, name):
    if type(v) is not int or not lo <= v <= hi: raise ValueError('label ' + name + ' outside supported integer domain')
    return v

def font_asset(path, sizes):
    """Return pinned outlines and check authoring bounds with FreeType."""
    from PIL import Image, ImageDraw, ImageFont, __version__ as pillow_version
    from fontTools.ttLib import TTFont
    raw = Path(path).read_bytes()
    if len(raw) > MAX_PACKAGE_BYTES or sha(raw) != FONT_SHA:
        raise ValueError('native captions require the pinned Days One TTF')
    with TTFont(BytesIO(raw)) as tt:
        cmap = tt.getBestCmap()
        if any(c not in cmap or cmap[c] == '.notdef' for c in SCALARS):
            raise ValueError('font lacks printable ASCII / full Russian coverage')
    faces, report = {}, []
    for em in sorted(sizes):
        font = ImageFont.truetype(BytesIO(raw), em * 4)
        ascent, descent = font.getmetrics()
        glyphs = {}
        for c in SCALARS:
            ch = chr(c)
            b = tuple(map(int,font.getbbox(ch, anchor='ls')))
            im = Image.new('L', (max(1,b[2]-b[0]), max(1,b[3]-b[1])))
            ImageDraw.Draw(im).text((-b[0],-b[1]), ch, font=font, anchor='ls', fill=255)
            ink = im.getbbox()
            if c == 32:
                if ink is not None: raise ValueError('unexpected space ink')
                bx, by, w, h = 0, 0, 0, 0
            else:
                if ink is None: raise ValueError('empty font glyph: '+ch)
                w, h = ink[2] - ink[0], ink[3] - ink[1]
                bx, by = b[0] + ink[0], b[1] + ink[1]
                if not (1 <= w <= 192 and 1 <= h <= 192 and -192 <= by <= 192 and -192 <= bx <= 192):
                    raise ValueError('font glyph raster/metric bounds')
            advance = round(font.getlength(ch)*64)
            if not 1 <= advance <= 192*64: raise ValueError('font advance bounds')
            glyphs[ch] = dict(width=w, height=h, x=bx, y=by, advance26_6=advance)
        faces[em] = glyphs
        report.append(dict(em=em, ascent=ascent, descent=descent, glyphs=len(glyphs)))
    return raw, faces, dict(sha256=sha(raw), format='TrueType', bytes=len(raw), faces=report,
        pillow_version=pillow_version, freetype_version=ImageFont.core.freetype2_version,
        preflight='Pillow/FreeType per-row fit; PLAYER selects the common size and baseline for peer captions from stb_truetype contours')



def caption_fields(region, source, asset):
    if set(region) - SUPPORTED_REGION_FIELDS:
        raise ValueError('unsupported native label fields')
    if region.get('native_preset',asset.get('native_preset')) != PRESET:
        raise ValueError('native_preset: menu-gradient is required for every bound row')
    text = region.get('render', region.get('ru'))
    if (not isinstance(text, str) or not 1 <= len(text) <= 120 or not text.strip()
            or not all(ord(c) in SCALARS for c in text)):
        raise ValueError('menu-gradient requires one bounded ASCII/Cyrillic heading')
    preferred = integer(region.get('font_size', 24), 8, 32, 'font_size')
    minimum = integer(region.get('minimum_font_size', 24), 8, preferred, 'minimum_font_size')
    align = region.get('align', 'left')
    if align not in ('left', 'center', 'right'):
        raise ValueError('label align')
    padding = integer(region.get('padding', 0), 0, 16, 'padding')
    layout = region.get('native_layout',asset.get('native_layout','original'))
    layouts = ('original', 'shared-title-left', 'before-sibling')
    if layout not in layouts: raise ValueError('unsupported native_layout')
    shared = layout == 'shared-title-left'
    adjacent = layout == 'before-sibling'
    anchor = sibling_anchor(source)
    if adjacent and (not anchor or align != 'right'):
        raise ValueError('before-sibling requires a bound sibling and right alignment')
    width, height = (154, 32) if shared else ((anchor[1], source['size'][1]) if adjacent else source['size'])
    if 'preserve_top' in source:
        if layout != 'original': raise ValueError('System caption band requires original layout')
        height -= source['preserve_top']
    if source.get('paint') == 'system-option' and not shared:
        # Six staggered System rows have the same space before the selector,
        # regardless of the Japanese text's width on the source atlas.
        width = 74
    values = (preferred, minimum, ('left', 'center', 'right').index(align), padding, width, height)
    return text, values, layouts.index(layout)


def outline_a_metrics(text, em, glyphs, width, height, padding, *, paint='menu', shared=False):
    import math
    tracking, inset, fit_width = CAPTION_ROLES[paint]
    if shared:
        tracking = 4
    left,right,top,bottom,pen = 100000,-1,100000,-1,16.0
    for ch in text:
        if ch == ' ': pen += em*4*.28; continue
        g = glyphs[ch]; x = round(pen+4)
        left,right = min(left,x),max(right,x+g['width'])
        top,bottom = min(top,g['y']),max(bottom,g['y']+g['height'])
        pen += g['width']+tracking
    original_width = right-left
    effect_extent = 2*inset
    fitted_width = min(original_width, max(0, 4*width - effect_extent - 8*padding)) if fit_width else original_width
    dense = [fitted_width+effect_extent,bottom-top+effect_extent]
    needed = [math.ceil(n/4) for n in dense]
    minimum_width = {'shop-category': 55, 'system-option': 65}.get(paint, MENU_MIN_INK_WIDTH_PERCENT)
    if shared:
        minimum_width = 62
    return dict(em=em, required_extent=needed, dense_body_extent=[fitted_width,bottom-top],
        source_ink_width=original_width,
        fits=(100*fitted_width >= minimum_width*original_width
              and all(n+2*padding <= v for n,v in zip(needed,(width,height)))))


def compile_labels(recipes_path, source_dir, elf_path, rpk_path, output, binding_path=PROFILE, *, font=FONT_FILE):
    p, digest = profile(binding_path)
    elf = Path(elf_path).read_bytes()
    read = elf_reader(elf, p)
    # Reuse bounded index recovery. No complete RPK hash or source mutation.
    from extract_texture_localization import inventory
    indexed = inventory(elf_path, rpk_path)
    for asset in p['assets']:
        matches = [r for r in indexed if r['root_ordinal'] == asset['root_ordinal'] and r['member_ordinal'] == asset['member_ordinal']]
        if len(matches) != 1: raise ValueError('native label FP source identity')
        row = matches[0]
        for key in ('offset', 'size', 'member_name', 'root_name'):
            if row[key] != asset[key]: raise ValueError('native label FP metadata drift')
        with Path(rpk_path).open('rb') as f:
            f.seek(row['offset']); packed = f.read(row['size'])
        if sha(packed) != asset['extent_sha256']: raise ValueError('native label RPK extent drift')
        source = ar.decompress_lzr(packed, 8 << 20)
        if sha(source) != asset['decoded_sha256']: raise ValueError('native label TIM2 source drift')
        if source_dir is not None:
            private = Path(source_dir) / 'sources' / (asset['id'] + '.tm2')
            if sha(private.read_bytes()) != asset['decoded_sha256']: raise ValueError('recipe source copy drift')
        registry = int(asset['registry'], 16)
        if read(registry, 12).hex() != asset['registry_bytes']: raise ValueError('native label registry drift')
    recipe_data = Path(recipes_path).read_bytes()
    recipes = decode(recipe_data)
    if recipes.get('format') != 'at1-texture-authoring-recipes-v1': raise ValueError('existing authoring recipe format required')
    assets = {}
    for a in recipes['assets']:
        if a['id'] in assets: raise ValueError('duplicate recipe asset identity')
        assets[a['id']] = a
    output_rows, report, pending, sizes = [], [], [], set()
    for s in p['labels']:
        a = assets.get(s['asset_id'])
        if a is None: continue  # explicit recipe subset; absent translations stay original
        if a.get('style') != 'menu': raise ValueError('native family requires menu style; other styles are texture-only')
        rs = [r for r in a['text_regions'] if r['ja'] == s['ja'] and r['rect'] == s['rect']]
        if len(rs) > 1: raise ValueError('duplicate recipe label identity')
        if not rs: continue
        text, values, layout = caption_fields(rs[0], s, a)
        preferred, minimum = values[:2]
        sizes.update(range(minimum, preferred + 1))
        pending.append((text, values, layout))
        raw = text.encode('utf-8')
        output_rows.append(CAPTION_ROW.pack(1, layout, int(s['sprite'], 16),
            *values, len(raw)) + raw)
        report.append({'asset_id': s['asset_id'], 'ja': s['ja'], 'rect': s['rect'], 'sprite': s['sprite'], 'index': s['index'], 'render': text,
                       'admitted_extent': s['size'], 'paint': s.get('paint', 'menu'),
                       'layout_policy': 'original sprite bounds; overflow retains original; no unproved expansion'})
    if not output_rows: raise ValueError('no confirmed native labels in recipes')
    # Enemy names, charge, PC settings and battle captions use these sizes
    # independently of the menu recipe.
    sizes.update((11, 12, 13, 14, 16, 19, 24))
    font_bytes, faces, font_report = font_asset(font, sizes)
    for row, (text, (preferred, minimum, _, padding, width, height), layout) in zip(report, pending):
        attempts = [outline_a_metrics(text, em, faces[em], width, height, padding, paint=row['paint'], shared=layout==1)
                    for em in range(preferred, minimum - 1, -1)]
        chosen = next((m for m in attempts if m['fits']), None)
        if chosen is None:
            raise ValueError(f'{row["sprite"]} {text!r} exceeds its caption box at the authored minimum')
        row.update(native_preset=PRESET, native_layout=('original', 'shared-title-left', 'before-sibling')[layout],
            admitted_extent=[width, height], fit=chosen, minimum_attempt=attempts[-1],
            layout_policy=('System caption column' if row['paint'] == 'system-option' else
                           'System caption band below original artwork' if height != row['admitted_extent'][1] else 'original sprite bounds',
                           'exact parent/caller guarded shared title only',
                           'authored width before the authenticated sibling')[layout],
            runtime_outcome='eligible (draw guards still required)')
    payload = (HEADER.pack(MAGIC, bytes.fromhex(p['elf_sha256']), bytes.fromhex(digest),
                          len(output_rows), len(font_bytes)) + font_bytes + b''.join(output_rows))
    payload += struct.pack('<I', zlib.crc32(payload))
    if len(payload) > MAX_PACKAGE_BYTES:
        raise ValueError('native label package budget')
    out = Path(output)
    out.parent.mkdir(parents=True, exist_ok=True)
    with out.open('xb') as f: f.write(payload)
    return {'format': 'at1-native-label-build-v3', 'font': font_report, 'recipes_sha256': sha(recipe_data), 'binding_sha256': digest,
        'payload_sha256': sha(payload), 'labels': report, 'count': len(report),
        'texture_only': ['asset scale', 'unbound regions/styles']}


def remaining_locale(source_dir, output, elf_sha):
    source_dir = source_dir.resolve(strict=True)
    output = output.resolve()
    if output.exists() or output.is_relative_to(source_dir):
        raise ValueError('remaining locale requires a new output directory outside its input')
    name = 'texture-localization.json'
    manifest_path = source_dir / name
    with manifest_path.open('rb') as stream:
        raw = stream.read((8 << 20) + 1)
    if len(raw) > 8 << 20:
        raise ValueError('texture localization manifest size bound')
    doc = json.loads(raw.decode('utf-8-sig'))
    if (doc.get('format'), doc.get('locale'), doc.get('elf_sha256')) != ('at1-texture-localization-v1', 'ru', elf_sha):
        raise ValueError('incompatible texture localization manifest')
    kept, seen = [], set()
    converted = unused = 0
    for row in doc['textures']:
        relative = row['path']
        if (not re.fullmatch(r'textures/[0-9a-f\-rx]{1,72}\.dds', relative)
                or relative in seen or relative != 'textures/' + row['key'] + '.dds'):
            raise ValueError('invalid texture localization payload path')
        seen.add(relative)
        source = row['source']
        member = source.get('member_name')
        if member in NATIVE_CAPTION_SHEETS:
            converted += 1
        elif (elf_sha == UNUSED_TEXTURE_ELF and member in UNUSED_TEXTURE_MEMBERS
              and (source.get('root_ordinal'), source.get('root_name')) == (2355, 'fpack/battle.fp')
              and (source.get('member_ordinal'), source.get('extent_sha256')) == UNUSED_TEXTURE_MEMBERS[member]):
            unused += 1
        else:
            kept.append(row)
    if not kept:
        raise ValueError('no remaining artwork; omit texture_locale in the resource selection')
    with tempfile.TemporaryDirectory(dir=output.parent) as workspace:
        stage = Path(workspace) / 'locale'
        (stage / 'textures').mkdir(parents=True)
        for row in kept:
            old = source_dir / row['path']
            if (old.is_symlink() or old.parent.is_symlink() or not old.is_file()
                    or not 128 <= old.stat().st_size == row['size'] <= 64 << 20):
                raise ValueError('localized artwork payload mismatch: ' + row['path'])
            copied = stage / row['path']
            shutil.copyfile(old, copied)
            if copied.stat().st_size != row['size'] or ar.file_digest(copied) != row['sha256']:
                raise ValueError('localized artwork payload mismatch: ' + row['path'])
        doc['textures'] = kept
        if 'counts' in doc:
            distinct = {row['source'].get('member_name') or row['source']['root_name']: row for row in kept}
            doc['counts'].update(unique_atlases=len(distinct),
                translated_regions=sum(len(row['text_regions']) for row in distinct.values()),
                physical_dds_variants=len(kept), physical_dds_bytes=sum(row['size'] for row in kept))
        (stage / name).write_text(json.dumps(doc,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
        stage.rename(output)
    return dict(removed_dds=converted + unused, converted_dds=converted,
                unused_dds=unused, remaining_dds=len(kept))


def main():
    a = argparse.ArgumentParser(description=__doc__)
    for name in ('recipes', 'elf', 'rpk', 'output'): a.add_argument('--' + name, type=Path, required=True)
    a.add_argument('--source-dir', type=Path, help='optional bitmap authoring input to authenticate against the retail archive')
    a.add_argument('--binding', type=Path, default=PROFILE)
    a.add_argument('--report', type=Path)
    a.add_argument('--font', type=Path, default=FONT_FILE, help='pinned Days One TTF (default: bundled authoring font)')
    a.add_argument('--texture-locale-source', type=Path, help='existing Russian DDS delivery')
    a.add_argument('--texture-locale-output', type=Path, help='new delivery with native caption sheets and unused retail assets removed')
    n = a.parse_args()
    if (n.texture_locale_source is None) != (n.texture_locale_output is None):
        a.error('texture-locale-source and texture-locale-output must be supplied together')
    result = compile_labels(n.recipes, n.source_dir, n.elf, n.rpk, n.output, n.binding, font=n.font)
    if n.texture_locale_source:
        result.update(remaining_locale(n.texture_locale_source,n.texture_locale_output,profile(n.binding)[0]['elf_sha256']))
    if n.report:
        with n.report.open('x', encoding='utf-8') as f: json.dump(result, f, ensure_ascii=False, indent=2)
    print(json.dumps({'count': result['count'], 'payload_sha256': result['payload_sha256']}))
if __name__ == '__main__': main()
