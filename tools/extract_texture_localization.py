#!/usr/bin/env python3
"""Bounded, retail-bound bitmap inventory. Never instantiate Source/full-RPK hash.

Private outputs contain original game imagery. The named source scope is not a
chronology claim. Decode only indexed single-picture TIM2 with explicit palette
semantics; refuse other layouts rather than invent a preview or replacement key.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import re
import struct
from pathlib import Path
from PIL import Image, ImageDraw
import artonelico_resources as ar

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
MAX_ASSET = 8 << 20
MAX_RETAINED = 128 << 20


def sha(data):
    return hashlib.sha256(data).hexdigest()


def inventory(elf_path, rpk_path):
    elf = Path(elf_path).read_bytes()
    roots = ar.read_retail_index(elf, Path(rpk_path).stat().st_size)
    segments = ar.elf_segments(elf)
    def off(va):
        return next(o + va - a for o, a, n in segments if a <= va < a + n)
    by_name = {e.name: (i, e) for i, e in enumerate(roots)}
    rows = []
    for i, e in enumerate(roots):
        if e.name.endswith('.lzr'):
            rows.append(dict(root_ordinal=i, root_name=e.name, root_sector=e.sector,
                             root_size=e.size, member_ordinal=None, member_name=None,
                             offset=e.offset, size=e.size))
    for i in range(671):
        descriptor = off(0x409da8) + i * 12
        nameva, tableva, count = struct.unpack_from('<III', elf, descriptor)
        no = off(nameva)
        name = elf[no:elf.index(b'\0', no)].decode('ascii')
        ordinal, e = by_name[name]
        for j, m in enumerate(ar.read_fp_index(elf, off(tableva), count, e.size)):
            rows.append(dict(root_ordinal=ordinal, root_name=name,
                root_sector=e.sector, root_size=e.size, fp_descriptor_ordinal=i,
                fp_descriptor_elf_offset=descriptor, member_table_elf_offset=off(tableva),
                member_ordinal=j, member_name=m.name, member_sector=m.sector,
                offset=e.offset + m.offset, size=m.size))
    return rows


_LOW_NIBBLES = bytes(value & 15 for value in range(256))
_HIGH_NIBBLES = bytes(value >> 4 for value in range(256))


def indexed_rgba(raw, size, palette, packed):
    if packed:
        # TIM indices are a linear low-nibble-first stream, including images
        # with odd row width whose next row starts in the same source byte.
        indices = bytearray(2 * len(raw))
        indices[::2] = raw.translate(_LOW_NIBBLES)
        indices[1::2] = raw.translate(_HIGH_NIBBLES)
    else:
        indices = raw
    image = Image.frombytes('P', size, indices)
    image.putpalette(palette, 'RGBA')
    return image.convert('RGBA')


def decode_tm2(data):
    if len(data) < 64 or data[:4] != b'TIM2' or struct.unpack_from('<H', data, 6)[0] != 1 or data[5] != 0:
        raise ValueError('unsupported TIM2 count/alignment')
    total, cs, ims, hs, colors = struct.unpack_from('<IIIHH', data, 16)
    pictfmt, mips, ct, it = struct.unpack_from('<4B', data, 32)
    width, height = struct.unpack_from('<HH', data, 36)
    tex0, tex1 = struct.unpack_from('<QQ', data, 40)
    if not (0 < width <= 1024 and 0 < height <= 1024) or hs < 48 or total != hs + ims + cs or 16 + total > len(data):
        raise ValueError('invalid TIM2 bounds')
    if mips != 1 or it not in (4, 5) or (ct & 63) != 3 or colors != (16 if it == 4 else 256):
        raise ValueError(f'unsupported TIM2 it={it} ct={ct} colors={colors} mips={mips}')
    expected = width * height // (2 if it == 4 else 1)
    if ims != expected or cs != colors * 4:
        raise ValueError('unsupported TIM2 padding/CLUT banks')
    raw = data[16 + hs:16 + hs + ims]
    clut = data[16 + hs + ims:16 + total]
    # TIM2 compound CLUT order exchanges index bits 3/4 for 256-colour CSM1;
    # high bit on ClutType declares already sequential palette storage.
    palette = [clut[i:i+4] for i in range(0, cs, 4)]
    if it == 5 and not (ct & 128):
        palette = [palette[(i & ~24) | ((i & 8) << 1) | ((i & 16) >> 1)] for i in range(256)]
    palette = b''.join(palette)
    image = indexed_rgba(raw, (width, height), palette, it == 4)
    meta = dict(width=width, height=height, image_type=it, clut_type=ct,
                tex0=f'{tex0:016x}', tex1=f'{tex1:016x}', image_offset=16+hs,
                image_size=ims, clut_size=cs, clut_rgba_sha256=sha(palette),
                raw_image_sha256=sha(raw), alpha_extrema=list(image.getchannel('A').getextrema()))
    return image, meta


def decode_tim(data):
    """PS1 TIM preview only. Runtime palette conversion/TEXA is NOT certified.

    Preserve source CLUT bank count and do not manufacture a native TEX0/key.
    Nonzero RGB555 entries are previewed opaque (raw128); actual per-bank alpha
    must be traced through the original TIM consumer before authoring a DDS.
    """
    if len(data) < 20 or data[:4] != b'\x10\0\0\0':
        raise ValueError('unsupported non-TIM source')
    flags = struct.unpack_from('<I', data, 4)[0]
    if flags not in (8, 9):
        raise ValueError('unsupported TIM format')
    cs, cx, cy, cw, ch = struct.unpack_from('<I4H', data, 8)
    colors = 16 if flags == 8 else 256
    if cs != 12 + cw * ch * 2 or cw != colors or 8 + cs + 12 > len(data):
        raise ValueError('invalid TIM palette bounds')
    start = 8 + cs
    size, ix, iy, iw, ih = struct.unpack_from('<I4H', data, start)
    width = iw * (4 if flags == 8 else 2)
    if size != 12 + iw * ih * 2 or start + size != len(data) or not (0 < width <= 1024 and 0 < ih <= 1024):
        raise ValueError('invalid TIM image bounds')
    raw = data[start+12:]
    palette = []
    for i in range(colors):
        c = struct.unpack_from('<H', data, 20+i*2)[0]
        palette.append(bytes(((c & 31)*255//31, ((c>>5)&31)*255//31,
                             ((c>>10)&31)*255//31, 128 if c else 0)))
    image = indexed_rgba(raw, (width, ih), b''.join(palette), flags == 8)
    return image, dict(width=width,height=ih,image_type='TIM4' if flags==8 else 'TIM8',
        clut_banks=ch, preview_clut_bank=0, alpha_certification='UNVERIFIED-original-TIM-conversion-needed',
        alpha_extrema=list(image.getchannel('A').getextrema()), raw_image_sha256=sha(raw))


def preview_rgba(image):
    out = image.copy()
    out.putalpha(image.getchannel('A').point(lambda a: min(255, a * 2)))
    return out


def extract(elf_path, rpk_path, output, pattern):
    output = Path(output)
    output.mkdir(parents=True, exist_ok=False)
    rows = inventory(elf_path, rpk_path)
    selected = [r for r in rows if re.search(pattern, (r['member_name'] or r['root_name']), re.I)]
    if sum(r['size'] for r in selected) > 48 << 20:
        raise ValueError('selected compressed extent budget exceeded')
    result, thumbs, read_bytes = [], [], 0
    with Path(rpk_path).open('rb') as f:
        for row in selected:
            r = dict(row)
            if r['size'] > MAX_ASSET:
                r['status'] = 'oversized'; result.append(r); continue
            f.seek(r['offset']); compressed = f.read(r['size']); read_bytes += len(compressed)
            if len(compressed) != r['size']:
                raise ValueError('truncated source')
            r['extent_sha256'] = sha(compressed)
            try:
                data = ar.decompress_lzr(compressed, MAX_ASSET) if compressed[:4] == b'LZR\0' else compressed
                r['decoded_sha256'] = sha(data)
                if data[:4] == b'TIM2':
                    image, meta = decode_tm2(data)
                elif data[:4] == b'\x10\0\0\0':
                    image, meta = decode_tim(data)
                else:
                    r['status'] = 'not-bitmap'; result.append(r); continue
                ident = f"r{r['root_ordinal']:04d}-m{r['member_ordinal'] if r['member_ordinal'] is not None else 'root'}"
                (output/'sources').mkdir(exist_ok=True)
                (output/'previews').mkdir(exist_ok=True)
                ext = '.tm2' if data[:4] == b'TIM2' else '.tim'
                (output/'sources'/f'{ident}{ext}').write_bytes(data)
                image.save(output/'sources'/f'{ident}.png')
                visible = preview_rgba(image)
                visible.save(output/'previews'/f'{ident}.png')
                r.update(meta, id=ident, status='decoded', source_png=f'sources/{ident}.png', source_tm2=f'sources/{ident}{ext}')
                thumb = visible.copy(); thumb.thumbnail((256, 192), Image.Resampling.NEAREST)
                thumbs.append((ident, (r['member_name'] or r['root_name']), thumb))
            except ValueError as e:
                r.update(status='unsupported', reason=str(e))
            result.append(r)
    for start in range(0, len(thumbs), 32):
        subset=thumbs[start:start+32]
        sheet=Image.new('RGB',(1120, len(range(0,len(subset),4))*232),(35,37,43)); d=ImageDraw.Draw(sheet)
        for j,(ident,name,im) in enumerate(subset):
            x=(j%4)*280; y=(j//4)*232
            d.text((x+4,y+2),ident,fill='white'); d.text((x+4,y+18),name[-40:],fill='white')
            sheet.paste(im,(x+4,y+36),im)
        sheet.save(output/f'inventory-{start//32:02d}.png')
    catalog=dict(format='at1-texture-source-inventory-v1',elf_sha256=ELF_SHA256,
        scope='static name-selected candidates; not 90-minute chronology or exhaustive bitmap coverage',
        inventory_count=len(rows), selected_count=len(selected), rpk_bytes_read=read_bytes,
        selection_regex=pattern, entries=result)
    (output/'catalog.json').write_text(json.dumps(catalog,ensure_ascii=False,indent=2)+'\n')
    (output/'names.json').write_text(json.dumps(rows,ensure_ascii=False,indent=2)+'\n')
    retained=sum(p.stat().st_size for p in output.rglob('*') if p.is_file())
    if retained > MAX_RETAINED:
        raise ValueError('retained private output exceeds 128MiB')
    return dict(selected=len(selected),decoded=len(thumbs),rpk_bytes_read=read_bytes,retained_bytes=retained)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--elf',type=Path,required=True); p.add_argument('--rpk',type=Path,required=True)
    p.add_argument('--output',type=Path);p.add_argument('--pattern',default='title|menu|battle|help|tutorial|system|common|mapname')
    p.add_argument('--names-only',action='store_true')
    a=p.parse_args()
    if a.names_only:
        rows=inventory(a.elf,a.rpk)
        print('\n'.join(f"{r['root_name']} :: {r['member_name']}" for r in rows if re.search(a.pattern,r['member_name'] or r['root_name'],re.I)))
    else:
        if not a.output:p.error('--output required')
        print(json.dumps(extract(a.elf,a.rpk,a.output,a.pattern)))
if __name__=='__main__': main()
