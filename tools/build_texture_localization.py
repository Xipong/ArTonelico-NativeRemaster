#!/usr/bin/env python3
"""Author source-bound RU bitmap regions, BC3 DDS and honest CPU proof sheets.

Keys must be supplied by a bound native upload witness, never inferred from
resource names/TBP/decoded RGBA hashes. Full-level source-upload proof is NOT
proof of a game's current CLAMP/CLUT/caller UV or a 90-minute route.
"""
from __future__ import annotations
import argparse
from collections import Counter
import io
import json
import math
from pathlib import Path
import unicodedata
import re
import struct
from functools import cache
import os
import shlex
import shutil
import subprocess
import sys
from PIL import Image, ImageDraw, ImageFont
import numpy as np
from extract_texture_localization import ELF_SHA256, decode_tm2, preview_rgba, sha

KEY = re.compile(r'[0-9a-f]+-[0-9a-f]+(?:-r\d+x\d+)?-[0-9a-f]{8}')


@cache
def bc3_alpha_indices():
    # Subtracting a block's minimum leaves only two unsigned byte inputs:
    # endpoint distance and sample distance from that minimum. BC3 uses
    # the endpoints first, then six descending integer interpolants.
    distances = np.arange(256, dtype=np.int16)
    palette = distances[:, None] * np.array([7, 0, 6, 5, 4, 3, 2, 1], dtype=np.int16) // 7
    error = np.abs(distances[None, :, None] - palette[:, None, :])
    return error.argmin(axis=2).astype(np.uint8)


def encode_bc3(image):
    if image.mode != 'RGBA' or image.width % 4 or image.height % 4:
        raise ValueError('BC3 requires RGBA and complete 4x4 blocks')
    out=io.BytesIO();image.save(out,format='DDS',pixel_format='DXT5')
    data=bytearray(out.getvalue())
    # Pillow's DDS writer uses a pitch-like LINEARSIZE. DDSD_LINEARSIZE must
    # carry the byte count of the entire compressed base level, not row pitch.
    struct.pack_into('<I',data,20,(image.width//4)*(image.height//4)*16)
    # Encode the BC3 alpha plane explicitly: retain each block's true extrema
    # (in particular raw GS 0/128) and choose nearest legal interpolation.
    # The stock encoder can shift edge alpha by >25 at raw-opacity128.
    alpha=np.asarray(image.getchannel('A'),dtype=np.int16)
    blocks = np.frombuffer(data, dtype=np.uint8, offset=128).reshape(image.height//4, image.width//4, 16)
    selectors = bc3_alpha_indices()
    shifts = np.arange(0, 48, 3, dtype=np.uint64)
    for row, encoded in enumerate(blocks):
        # Each row of values is one 4x4 BC3 block in row-major pixel order.
        # Bound temporary storage to one block-row even for the largest DDS.
        values = alpha[row*4:row*4+4].reshape(4, -1, 4).transpose(1, 0, 2).reshape(-1, 16)
        maximum = values.max(axis=1)
        minimum = values.min(axis=1)
        nearest = selectors[(maximum-minimum)[:, None], values-minimum[:, None]]
        packed = (nearest.astype(np.uint64) << shifts).sum(axis=1, dtype=np.uint64)
        encoded[:, 0] = maximum
        encoded[:, 1] = minimum
        encoded[:, 2:8] = packed.astype('<u8', copy=False).view(np.uint8).reshape(-1, 8)[:, :6]
    if data[84:88]!=b'DXT5' or len(data)!=128+image.width*image.height:
        raise ValueError('encoder did not produce exact legacy BC3')
    return bytes(data)


# These are defaults, not a palette restriction. Region colours override each
# channel independently and stay in the original raw GS alpha range.
STYLE_COLORS = {
    'ring': ((81,81,120,128), (255,255,255,88)),
    'map': ((65,55,140,128), (255,255,255,128)),
    'config': ((81,81,120,128), (255,255,255,128)),
    'wm': ((255,255,255,128), (74,34,182,66)),
    'wm_dim': ((185,186,244,128), (1,1,1,128)),
    'plain': ((255,255,255,128), (255,255,255,128)),
    'battle': ((255,255,255,128), (0,0,0,128)),
    'battle_purple': ((248,231,255,128), (52,1,214,127)),
    'result': ((0,108,255,128), (255,255,255,128)),
}
MENU_COLORS = ((81,96,131,128), (212,220,243,128))


def _integer(value, name, minimum=None):
    if type(value) is not int or (minimum is not None and value < minimum):
        raise ValueError(f'{name} must be an integer' +
                         (f' >= {minimum}' if minimum is not None else ''))
    return value


def _rgba(value, name):
    if (not isinstance(value, (list, tuple)) or len(value) != 4 or
            any(type(v) is not int or not 0 <= v <= limit
                for v, limit in zip(value, (255,255,255,128)))):
        raise ValueError(f'{name} requires four integers: RGB 0..255, raw GS alpha 0..128')
    return tuple(value)


def _typography(align, padding, letter_spacing):
    if not isinstance(align, str) or align not in ('left', 'center', 'right'):
        raise ValueError('align must be left, center or right')
    _integer(padding, 'padding', 0)
    _integer(letter_spacing, 'letter_spacing')


def _rect(rect):
    if not isinstance(rect, (list, tuple)) or len(rect) != 4:
        raise ValueError('rect requires four source-pixel integers')
    for v in rect:
        _integer(v, 'rect coordinate')
    if min(rect[:2]) < 0 or min(rect[2:]) <= 0:
        raise ValueError('region outside source')


def _tracked_text(text):
    # Per-character tracking is not a shaping engine. Refuse clusters/RTL instead
    # of silently detaching accents or breaking cursive/contextual forms.
    for c in text:
        category = unicodedata.category(c)
        if c == '\n':
            continue
        if (category[0] in 'MC' or unicodedata.bidirectional(c) in ('R','AL','AN') or
                (category[0] == 'L' and
                 not unicodedata.name(c, '').startswith(('LATIN ', 'CYRILLIC ', 'GREEK ')))):
            raise ValueError('letter_spacing supports uncombined Latin/Cyrillic/Greek text only; '
                             'use zero tracking for shaped or combining text')


def _layout_label(text, font, spacing, stroke, tracking=0, align='left'):
    """Return the exact measurement and draw runs; no glyph bitmap resampling.

    Zero tracking deliberately retains Pillow's original whole-run layout. For
    tracked simple scripts, disable optional ligatures and retain FreeType's
    fractional advances and kerning before adding source-pixel tracking.
    """
    d = ImageDraw.Draw(Image.new('RGBA', (1,1)))
    if not tracking:
        return d.multiline_textbbox((0,0), text, font=font, spacing=spacing,
                                    stroke_width=stroke, align=align), None
    _tracked_text(text)
    features = ['-liga', '-clig'] if font.layout_engine == ImageFont.Layout.RAQM else None
    # Derive the same baseline step as the whole-run renderer, not glyph height.
    one = d.multiline_textbbox((0,0), 'A', font=font, spacing=spacing, stroke_width=stroke)
    two = d.multiline_textbbox((0,0), 'A\nA', font=font, spacing=spacing, stroke_width=stroke)
    step = two[3] - one[3]
    lines = []
    for line in text.split('\n'):
        runs, boxes = [], []
        for i, c in enumerate(line):
            # Prefix includes the preceding kerning pair; subtract the current
            # advance to get its origin. A bitmap's ink width is NOT an advance.
            x = font.getlength(line[:i+1], features=features) - font.getlength(c, features=features) + i*tracking
            runs.append((x, c))
            boxes.append(d.textbbox((x,0), c, font=font, stroke_width=stroke, features=features))
        box = (min(b[0] for b in boxes), min(b[1] for b in boxes),
               max(b[2] for b in boxes), max(b[3] for b in boxes)) if boxes else (0,0,0,0)
        lines.append((runs, box))
    width = max(b[2]-b[0] for _, b in lines)
    runs, boxes = [], []
    for j, (line, box) in enumerate(lines):
        offset = {'left': 0, 'center': (width-box[2]+box[0])/2,
                  'right': width-box[2]+box[0]}[align] - box[0]
        for x, c in line:
            runs.append((x+offset, j*step, c, features))
        boxes.append((box[0]+offset, box[1]+j*step, box[2]+offset, box[3]+j*step))
    return (0, min(b[1] for b in boxes), width, max(b[3] for b in boxes)), runs


def fit_text(text, fontpath, rect, scale, preferred=18, minimum=8, stroke=1, *,
             align='left', padding=1, letter_spacing=0):
    """Fit real font outlines, never stretch/chop text or go below minimum.

    Original positional API and (font, bbox, line_spacing) result are retained.
    New controls are optional keyword-only arguments in source-pixel units.
    """
    _integer(scale, 'scale')
    if scale not in (1,2,4):
        raise ValueError('integer source scale only')
    _rect(rect)
    _typography(align, padding, letter_spacing)
    if not isinstance(text, str):
        raise ValueError('rendered text must be a string')
    for value, name in ((preferred,'font_size'), (minimum,'minimum_font_size'), (stroke,'stroke_width')):
        if type(value) not in (int, float) or not math.isfinite(value) or value < (0 if name == 'stroke_width' else 1):
            raise ValueError(f'{name} must be a finite number ' + ('>= 0' if name == 'stroke_width' else '>= 1'))
    if minimum > preferred:
        raise ValueError('minimum_font_size must not exceed font_size')
    w,h = (rect[2]-2*padding)*scale, (rect[3]-2*padding)*scale
    for px in range(math.floor(preferred*scale), math.ceil(minimum*scale)-1, -1):
        font = ImageFont.truetype(str(fontpath), px)
        box, _ = _layout_label(text, font, 0, round(stroke*scale), letter_spacing*scale, align)
        if box[2]-box[0] <= w and box[3]-box[1] <= h:
            return font, box, 0
    raise ValueError(f'text does not fit declared source rectangle at minimum {minimum}px '
                     f'(padding={padding}, letter_spacing={letter_spacing}): {text}')


def _render_label(size, transparent, text, font, box, spacing, stroke,
                  fill, outline, align, padding, tracking):
    """Rasterize with a guard, reject clipping, then return the declared tile."""
    w,h = size
    bx,by,bw,bh = box[0],box[1],box[2]-box[0],box[3]-box[1]
    left = {'left': padding, 'center': padding+(w-2*padding-bw)//2,
            'right': w-padding-bw}[align]
    pos = (left-bx, (h-bh)//2-by)
    guard = max(2, stroke+2)
    tile = Image.new('RGBA', (w+2*guard,h+2*guard), transparent)
    d = ImageDraw.Draw(tile)
    origin = (pos[0]+guard, pos[1]+guard)
    _, runs = _layout_label(text, font, spacing, stroke, tracking, align)
    if runs is None:
        d.multiline_text(origin, text, font=font, spacing=spacing, align=align,
                         fill=fill, stroke_width=stroke, stroke_fill=outline)
    else:
        # Paint all outlines first so tight tracking cannot paint one glyph's
        # outline over its neighbour's fill. Both passes use identical origins.
        if stroke:
            for x,y,c,features in runs:
                d.text((origin[0]+x,origin[1]+y), c, font=font, features=features,
                       fill=outline, stroke_width=stroke, stroke_fill=outline)
        for x,y,c,features in runs:
            d.text((origin[0]+x,origin[1]+y), c, font=font, features=features, fill=fill)
    changed = np.any(np.asarray(tile) != transparent, axis=2)
    inside = np.zeros(changed.shape, bool)
    inside[guard+padding:guard+h-padding, guard+padding:guard+w-padding] = True
    if np.any(changed & ~inside):
        raise ValueError('text raster exceeds declared padded rectangle; no clipped output written')
    ys,xs = np.nonzero(changed)
    raster_box = [int(xs.min())-guard,int(ys.min())-guard,
                  int(xs.max())+1-guard,int(ys.max())+1-guard] if len(xs) else None
    return tile.crop((guard,guard,guard+w,guard+h)), raster_box


def author(source, regions, fontpath, scale, style):
    _integer(scale, 'scale')
    if scale not in (1,2,4):raise ValueError('integer source scale only')
    if source.mode != 'RGBA' or source.getchannel('A').getextrema()[1] > 128:
        raise ValueError('source requires RGBA with raw GS alpha 0..128')
    master=source.resize((source.width*scale,source.height*scale),Image.Resampling.NEAREST)
    original=np.array(master)
    allowed=np.zeros((master.height,master.width),bool)
    colours=Counter(p for p in source.get_flattened_data() if p[3]==0)
    if not colours:
        raise ValueError('source has no transparent erase colour; background restoration unsupported')
    transparent=colours.most_common(1)[0][0]
    checks=[]
    for region in regions:
        _rect(region['rect'])
        x,y,w,h=region['rect']
        if x+w>source.width or y+h>source.height:
            raise ValueError('region outside source')
        if allowed[y*scale:(y+h)*scale,x*scale:(x+w)*scale].any():
            raise ValueError('overlapping source text regions')
        align=region.get('align','left');padding=region.get('padding',1)
        tracking=region.get('letter_spacing',0)
        _typography(align,padding,tracking)
        fill,outline=STYLE_COLORS.get(style,MENU_COLORS)
        fill=_rgba(region.get('fill_rgba',fill),'fill_rgba')
        outline=_rgba(region.get('outline_rgba',outline),'outline_rgba')
        stroke=region.get('stroke_width',1)
        text=region.get('render',region['ru'])
        font,box,spacing=fit_text(text,fontpath,region['rect'],scale,
            preferred=region.get('font_size',18),minimum=region.get('minimum_font_size',8),stroke=stroke,
            align=align,padding=padding,letter_spacing=tracking)
        bw,bh=box[2]-box[0],box[3]-box[1]
        tile,raster_box=_render_label((w*scale,h*scale),transparent,text,font,box,spacing,
            round(stroke*scale),fill,outline,align,padding*scale,tracking*scale)
        allowed[y*scale:(y+h)*scale,x*scale:(x+w)*scale]=True
        master.paste(tile,(x*scale,y*scale))
        checks.append(dict(ja=region['ja'],ru=region['ru'],rect=region['rect'],
            rendered_ru=text,stroke_width=stroke,fill_rgba=list(fill),outline_rgba=list(outline),
            align=align,padding=padding,letter_spacing=tracking,
            native_font_px=font.size/scale,ink_size=[bw/scale,bh/scale],
            raster_bbox=None if raster_box is None else [v/scale for v in raster_box],
            raster_within_padding=True,fits=True))
    if not np.array_equal(original[~allowed],np.array(master)[~allowed]):
        raise ValueError('non-text pixels changed in authoring master')
    return master,checks,allowed


def proof_sheet(source, master, decoded, title):
    # Display raw PS2 alpha128 as opaque only in the proof, never in DDS.
    originals=[source,master.resize(source.size,Image.Resampling.LANCZOS),decoded.resize(source.size,Image.Resampling.LANCZOS)]
    labels=['JA source 1x','RU master 1x CPU projection','RU BC3 readback 1x CPU projection']
    width=max(1100,source.width*3*3+80)
    sheet=Image.new('RGB',(width,100+source.height*4+source.height+70),(29,31,39));d=ImageDraw.Draw(sheet)
    d.text((12,10),title,fill='white');d.text((12,27),'STATIC CPU FILE PROOF / NOT GAME OR GPU / integer 3x enlarged below',fill='white')
    for i,(im,label) in enumerate(zip(originals,labels)):
        x=12+i*(width//3);d.text((x,49),label,fill='white')
        shown=preview_rgba(im)
        sheet.paste(shown,(x,70),shown)
        d.text((x,source.height+85),'integer 3x of above',fill='white')
        shown=shown.resize((im.width*3,im.height*3),Image.Resampling.NEAREST)
        sheet.paste(shown,(x,source.height+105),shown)
    return sheet


def build(source_dir, recipe_path, witness_path, fontpath, output):
    source_dir,output=Path(source_dir),Path(output)
    def decoded_rows(data):
        catalog=json.loads(data)
        if catalog['elf_sha256']!=ELF_SHA256:raise ValueError('source catalog binding')
        return {r['id']:r for r in catalog['entries'] if r.get('status')=='decoded'}
    catalog_data=(source_dir/'catalog.json').read_bytes()
    witness_data=Path(witness_path).read_bytes()
    recipe_data=Path(recipe_path).read_bytes()
    source_identities=dict(catalog_sha256=sha(catalog_data), recipe_sha256=sha(recipe_data),
                           key_witness_sha256=sha(witness_data))
    catalogs={source_dir:decoded_rows(catalog_data)}
    keys={r['id']:r for r in json.loads(witness_data)['rows']}
    recipes=json.loads(recipe_data)['assets']
    del catalog_data, witness_data, recipe_data
    if not 1<=len(recipes)<=4096:raise ValueError('nonempty bounded asset recipes required')
    rows=[];checks=[]
    for recipe in recipes:
        subdir=recipe.get('source_subdir','')
        if subdir and not re.fullmatch('[A-Za-z0-9_-]+',subdir):raise ValueError('unsafe source subdirectory')
        source_base=source_dir/subdir
        if source_base not in catalogs:
            catalogs[source_base]=decoded_rows((source_base/'catalog.json').read_bytes())
        ident=recipe['id'];row=catalogs[source_base][ident]
        raw=(source_base/row['source_tm2']).read_bytes()
        source_sha=sha(raw)
        if source_sha!=row['decoded_sha256']:raise ValueError('source TIM2 drift')
        source,meta=decode_tm2(raw)
        witnessrow=keys.get(ident)
        if not witnessrow or witnessrow['source_sha256']!=source_sha or not KEY.fullmatch(witnessrow['key']):
            raise ValueError('missing native-source key witness; leave unsupported asset unmapped')
        key=witnessrow['key'];scale=recipe.get('scale',4)
        master,fit,allowed=author(source,recipe['text_regions'],fontpath,scale,recipe['style'])
        data=encode_bc3(master)
        decoded=Image.open(io.BytesIO(data)).convert('RGBA')
        if decoded.size!=master.size or decoded.getchannel('A').getextrema()[1]>128:
            raise ValueError('DDS dimensions/raw GS alpha contract')
        ma=np.array(master).astype(int);de=np.array(decoded).astype(int)
        alpha_error=np.abs(ma[:,:,3]-de[:,:,3])
        if int(alpha_error.max())>9 or np.any(de[:,:,3][ma[:,:,3]==0]):
            raise ValueError('BC3 alpha error / transparent-edge contract')
        outside_visible=(~allowed)&(ma[:,:,3]>0)
        nontext_rgb_error=int(np.abs(ma[:,:,:3]-de[:,:,:3])[outside_visible].max()) if outside_visible.any() else 0
        delivery=output/'delivery'
        (delivery/'textures').mkdir(parents=True,exist_ok=True)
        for dirname in ('masters','proofs'): (output/dirname).mkdir(parents=True,exist_ok=True)
        dest=delivery/'textures'/f'{key}.dds';dest.write_bytes(data)
        master.save(output/'masters'/f'{ident}-ru.png')
        # Proof decodes the delivered file from disk, not an in-memory stand-in.
        readback=Image.open(dest).convert('RGBA')
        proof_sheet(source,master,readback,ident+' / '+row['member_name']).save(output/'proofs'/f'{ident}-before-after.png')
        native=preview_rgba(readback.resize(source.size,Image.Resampling.LANCZOS))
        native.save(output/'proofs'/f'{ident}-ru-native.png')
        preview_rgba(readback).save(output/'proofs'/f'{ident}-ru-4x.png')
        src={k:row[k] for k in ('root_ordinal','root_name','member_ordinal','member_name','extent_sha256')}
        src.update({k:row[k] for k in ('root_sector','root_size','member_sector') if k in row})
        src.update(extent_offset=row['offset'],extent_size=row['size'])
        rows.append(dict(key=key,path='textures/'+key+'.dds',size=len(data),sha256=sha(data),
            width=master.width,height=master.height,source_width=source.width,source_height=source.height,
            source=src,text_regions=[{k:r[k] for k in ('ja','ru','rect')} for r in recipe['text_regions']]))
        checks.append(dict(id=ident,key=key,dimensions=list(master.size),source_dimensions=list(source.size),
            master_nontext_preserved_exact=True,alpha_extrema=list(readback.getchannel('A').getextrema()),
            alpha_max_abs_bc3_error=int(alpha_error.max()),nontext_visible_max_rgb_bc3_error=nontext_rgb_error,
            source_upload_key_supported=True,actual_game_match=False,textfit=fit))
    if len({r['key'] for r in rows})!=len(rows):raise ValueError('duplicate native keys')
    manifest=dict(format='at1-texture-localization-v1',locale='ru',elf_sha256=ELF_SHA256,
        scope='bounded source-bound bitmap atlases; full-level native CPU upload keys only; not 90-minute coverage or game draw acceptance',
        source_identities={**source_identities,'font_sha256':sha(Path(fontpath).read_bytes())},textures=rows)
    (output/'delivery'/'texture-localization.json').write_text(json.dumps(manifest,ensure_ascii=False,indent=2)+'\n')
    report=dict(format='at1-texture-localization-validation-v1',assets=len(rows),
        translated_regions=sum(len(r['text_regions']) for r in rows),dds='legacy BC3/DXT5 single base level',
        actual_gpu_or_game_run=False,actual_route_coverage=False,checks=checks)
    (output/'validation.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n')
    return report


def build_format_variants(source_dir, inventory_path, witness_path, base_delivery, runtime_dir, output):
    """Reuse authored DDS bytes at content-derived native indexed-family keys.

    This is a producer/consumer witness, not a claim about unobserved draws.
    Requires AGENT_OBJ_DIR for the disposable CPU compiler output; never builds
    or modifies the native game. The original delivery is strictly read-only.
    """
    source_dir, base_delivery, runtime_dir, output = map(Path, (source_dir, base_delivery, runtime_dir, output))
    if output.exists():
        raise ValueError('format-variant output must be fresh; preserve frozen packs')
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    project = Path(__file__).resolve().parents[1]
    helper = project/'tools/texture_localization_variants_cpu.cpp'
    gpu = runtime_dir/'runtime/src/render/gpu'
    core = runtime_dir/'core'
    shared_gpu = core/'runtime/src/render/gpu'
    includes = (gpu, shared_gpu, runtime_dir/'runtime/include', core/'runtime/include',
                runtime_dir/'engine/include', core/'engine/include', core/'engine/vulkan/include',
                project/'native', project/'tests')
    binary = obj/'texture-format-keys'
    cmd = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1',
           '-ffp-contract=off', '-pthread', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
           '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Wno-unused-label',
           '-Wno-missing-field-initializers', *('-I'+str(p) for p in includes), str(helper),
           str(gpu/'at1_hd_textures.cpp'), '-o', str(binary)]
    subprocess.run(cmd, check=True, timeout=240)
    manifest = json.loads((base_delivery/'texture-localization.json').read_text())
    if manifest.get('format') != 'at1-texture-localization-v1' or manifest.get('elf_sha256') != ELF_SHA256:
        raise ValueError('base delivery binding')
    inventory = {r['id']: r for r in json.loads(Path(inventory_path).read_text())['entries'] if 'id' in r}
    witnesses = json.loads(Path(witness_path).read_text())['rows']
    by_key = {r['key']: r for r in witnesses}
    rows, records, assets, seen = [], [], [], set()
    delivery = obj/'texture-format-delivery'
    textures = delivery/'textures'
    textures.mkdir(parents=True)
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}

    def probe(source, psm, require_load=False):
        root = textures if require_load else base_delivery/'textures'
        p = subprocess.run([str(binary), str(source), format(psm, 'x'), str(root),
                            *(['--locale'] if require_load else [])], env=env,
                           capture_output=True, text=True, timeout=60)
        if p.returncode:
            raise RuntimeError(p.stdout+p.stderr)
        match = re.search(r'^SOURCE_UPLOAD_KEY (\S+) indexed_match=(\d)', p.stdout, re.M)
        if not match or not KEY.fullmatch(match[1]) or (require_load and match[2] != '1'):
            raise ValueError('native format key/readback missing')
        return match[1], p.stdout, p.stderr

    for base in manifest['textures']:
        witness = by_key[base['key']]
        ident = witness['id']
        source_row = inventory[ident]
        source = (source_dir/source_row['source_directory']/source_row['source_tm2']).resolve()
        if not source.is_relative_to(source_dir.resolve()):
            raise ValueError('source outside inventory root')
        raw = source.read_bytes()
        source_sha = sha(raw)
        if source_sha != witness['source_sha256'] or source_sha != source_row['decoded_sha256']:
            raise ValueError('source TIM2 drift')
        data = (base_delivery/base['path']).read_bytes()
        dds_sha = sha(data)
        if len(data) != base['size'] or dds_sha != base['sha256']:
            raise ValueError('authored DDS drift')
        # The helper validates the ORIGINAL header before permitting this family.
        family = (0x14, 0x24, 0x2c) if raw[35] == 4 else (0x13, 0x1b)
        asset = dict(id=ident, original_key=base['key'], source_sha256=source_sha,
                     dds_sha256=dds_sha, translated_regions=len(base['text_regions']), keys=[])
        for psm in family:
            key, _, _ = probe(source, psm)
            if psm == family[0] and key != base['key']:
                raise ValueError('original native key changed')
            if key.split('-')[1] != base['key'].split('-')[1]:
                raise ValueError('native variant CLUT changed')
            if key in seen:
                raise ValueError('duplicate native format key')
            seen.add(key)
            # COPY bytes, not writable hardlinks or repainting. The format key
            # includes the production stream hash, not just different PSM bits.
            dest = textures/(key+'.dds')
            dest.write_bytes(data)
            loaded, stdout, stderr = probe(source, psm, require_load=True)
            if loaded != key:
                raise ValueError('native key changed on locale readback')
            rows.append(dict(base, key=key, path='textures/'+key+'.dds'))
            records.append(dict(id=ident, psm=f'{psm:02x}', key=key, source_sha256=source_sha,
                                stdout=stdout, stderr=stderr, actual_game_draw_observed=False))
            asset['keys'].append(key)
        assets.append(asset)
    counts = dict(unique_atlases=len(assets), translated_regions=sum(a['translated_regions'] for a in assets),
                  physical_dds_variants=len(rows), physical_dds_bytes=sum(r['size'] for r in rows))
    manifest.update(textures=rows, counts=counts, coverage_verified=False,
                    scope='source-bound authored atlases; content-derived T4/T4HL/T4HH or T8/T8H variants; RGBA32 CSM0 CSA0 CLUT, full level CLAMP0, no mips; 90-minute coverage unknown')
    manifest['source_identities'] = dict(manifest['source_identities'],
        base_manifest_sha256=sha((base_delivery/'texture-localization.json').read_bytes()),
        format_witness='immutable image/palette content key; see authoring-root native-format-witness.json')
    (delivery/'texture-localization.json').write_text(json.dumps(manifest, ensure_ascii=False, indent=2)+'\n')
    report = dict(format='at1-texture-native-format-witness-v1', counts=counts, coverage_verified=False,
                  method='source-owned image and palette -> native content key -> locale-only DDS pixels; no GPU/game',
                  limitations='no unsupported CPSM16 conversion, CLAMP regions or mip guesses; only help-header draw is separately runtime-observed',
                  pipeline_sha256={str(p):sha(p.read_bytes()) for p in (
                      Path(__file__), helper, project/'tests/native_hd_fixture.hpp',
                      shared_gpu/'native_image_binding.hpp', shared_gpu/'native_image_resources.hpp', gpu/'at1_hd_textures.cpp',
                      shared_gpu/'replacement_stream.hpp', shared_gpu/'replacement_digest.hpp',
                      shared_gpu/'replacement_intake.hpp', shared_gpu/'replacement_residency.hpp',
                      shared_gpu/'replacement_name.hpp', shared_gpu/'replacement_worker.hpp')},
                  assets=assets, rows=records)
    output.mkdir()
    shutil.copytree(delivery, output/'delivery')
    (output/'native-format-witness.json').write_text(json.dumps(report, ensure_ascii=False, indent=2)+'\n')
    return counts


def main():
    if len(sys.argv)>1 and sys.argv[1]=='variants':
        p=argparse.ArgumentParser(description='Reuse frozen authored DDS at native content-derived indexed format keys')
        for n in ('source-dir','inventory','key-witness','base-delivery','runtime-dir','output'):
            p.add_argument('--'+n,type=Path,required=True)
        a=p.parse_args(sys.argv[2:])
        print(json.dumps(build_format_variants(a.source_dir,a.inventory,a.key_witness,a.base_delivery,a.runtime_dir,a.output)))
        return
    p=argparse.ArgumentParser(description=__doc__)
    for n in ('source-dir','recipes','key-witness','font','output'):p.add_argument('--'+n,type=Path,required=True)
    a=p.parse_args();r=build(a.source_dir,a.recipes,a.key_witness,a.font,a.output)
    print(json.dumps({k:v for k,v in r.items() if k!='checks'}))
if __name__=='__main__':main()
