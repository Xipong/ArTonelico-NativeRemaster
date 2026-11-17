#!/usr/bin/env python3
"""Lossless indexed PNG editing for a narrow linear TIM2 layout.

Raw alpha/header remain baseline bytes; RGB palette edits require opt-in.
Output TIM2 is input to the existing explicit edit/rebind producer, not runtime authorization. Linux/WSL
no-overwrite file publication; no game images are bundled with this tool.
"""
import argparse
import hashlib
import importlib.util
import io
import os
from pathlib import Path
import secrets
import struct
from PIL import Image, PngImagePlugin


def sibling(name):
    spec=importlib.util.spec_from_file_location('_indexed_'+name[:-3],Path(__file__).with_name(name))
    module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
    return module


format_helper=sibling('at1_tim2.py')
fs=sibling('asset_filesystem.py')
MAX_BYTES=16<<20
MAX_PNG=16<<20
MARKER='at1-indexed-tim2-baseline-sha256'


def sha(data):return hashlib.sha256(data).hexdigest()


def layout(data):
    if not 64<=len(data)<=MAX_BYTES:raise ValueError('TIM2 byte bounds')
    envelope=format_helper.inspect_tim2(data)
    if (data[4] not in (3,4) or data[5]!=0 or len(envelope.get('pictures',[]))!=1):
        raise ValueError('unsupported TIM2 version/alignment/picture count')
    p=envelope['pictures'][0]
    header=struct.unpack_from('<H',data,28)[0]
    # No mip/extended header, unknown picture format, padding or extra CLUT banks.
    if (p['offset']!=16 or header!=48 or p['picture_format']!=0 or p['mipmaps']!=1
            or p['image_type'] not in (4,5) or p['clut_type'] not in (3,131)
            or not 1<=p['width']<=1024 or not 1<=p['height']<=1024
            or p['size']+16!=len(data)):
        raise ValueError('unsupported indexed TIM2 layout')
    count=16 if p['image_type']==4 else 256
    pixels=p['width']*p['height']
    if (p['image_type']==4 and pixels%2 or p['clut_colors']!=count
            or p['clut_bytes']!=count*4 or p['image_bytes']!=pixels//(2 if count==16 else 1)):
        raise ValueError('unsupported indexed TIM2 image/CLUT size')
    start=64;end=start+p['image_bytes']
    packed=data[start:end]
    indices=bytes(n for value in packed for n in (value&15,value>>4)) if count==16 else packed
    colors=[data[end+i*4:end+i*4+4] for i in range(count)]
    if count==256 and p['clut_type']==3:
        colors=[colors[(i&~24)|((i&8)<<1)|((i&16)>>1)] for i in range(count)]
    rgb=b''.join(c[:3] for c in colors)+bytes((256-count)*3)
    alpha=bytes(min(255,c[3]*2) for c in colors)+bytes([255])*(256-count)
    return p,indices,rgb,alpha


def export_png(data):
    p,indices,rgb,alpha=layout(data)
    image=Image.frombytes('P',(p['width'],p['height']),indices)
    image.putpalette(rgb)
    info=PngImagePlugin.PngInfo();info.add_text(MARKER,sha(data))
    result=io.BytesIO();image.save(result,format='PNG',pnginfo=info,transparency=alpha,bits=8,optimize=False)
    return result.getvalue()


def import_png(data,png,*,confirmed_baseline_sha256=None,allow_palette_rgb=False):
    p,_,rgb,alpha=layout(data)
    baseline_sha=sha(data)
    if confirmed_baseline_sha256 is not None and confirmed_baseline_sha256!=baseline_sha:
        raise ValueError('explicit baseline SHA mismatch')
    if not 33<=len(png)<=MAX_PNG or png[:8]!=b'\x89PNG\r\n\x1a\n':raise ValueError('PNG byte bounds/signature')
    if struct.unpack_from('>I',png,8)[0]!=13 or png[12:16]!=b'IHDR':raise ValueError('PNG IHDR required')
    width,height,depth,color,compression,filtering,interlace=struct.unpack_from('>IIBBBBB',png,16)
    if ((width,height)!=(p['width'],p['height']) or (depth,color,compression,filtering,interlace)!=(8,3,0,0,0)):
        raise ValueError('PNG must retain indexed8 dimensions/layout')
    # Reject animation before asking Pillow to decode frames. Bound every chunk.
    at=8
    while at<len(png):
        if len(png)-at<12:raise ValueError('truncated PNG chunk')
        size=struct.unpack_from('>I',png,at)[0]
        if size>len(png)-at-12:raise ValueError('PNG chunk bounds')
        if png[at+4:at+8] in (b'acTL',b'fcTL',b'fdAT'):raise ValueError('animated PNG refused')
        at+=size+12
    with Image.open(io.BytesIO(png)) as image:
        if (image.format!='PNG' or image.mode!='P' or image.size!=(width,height)
                or getattr(image,'n_frames',1)!=1):
            raise ValueError('PNG mode binding mismatch')
        marker=image.info.get(MARKER)
        if marker is not None and marker!=baseline_sha:
            raise ValueError('PNG baseline marker mismatch')
        if marker is None and confirmed_baseline_sha256!=baseline_sha:
            raise ValueError('PNG baseline marker missing; explicitly confirm the original TIM2 with --confirm-baseline-sha256 SHA')
        transparency=image.info.get('transparency')
        if transparency is None:visible_alpha=bytes([255])*256
        elif type(transparency) is int and 0<=transparency<256:
            visible_alpha=bytes(0 if i==transparency else 255 for i in range(256))
        elif isinstance(transparency,bytes) and len(transparency)<=256:
            visible_alpha=transparency+bytes([255])*(256-len(transparency))
        else:raise ValueError('PNG transparency representation')
        edited_rgb=bytes(image.getpalette() or [])
        count=p['clut_colors']
        # PSMT4 PNG padding is not a real palette bank. Never silently discard edits.
        if visible_alpha!=alpha:raise ValueError('PNG transparency changed')
        if len(edited_rgb)!=len(rgb) or edited_rgb[count*3:]!=rgb[count*3:]:
            raise ValueError('PNG palette length/padding changed')
        if not allow_palette_rgb and edited_rgb!=rgb:
            raise ValueError('PNG palette changed; RGB edits require --allow-palette-rgb')
        image.load();indices=image.tobytes()
    if len(indices)!=width*height or (p['image_type']==4 and any(i>=16 for i in indices)):
        raise ValueError('PNG index range')
    packed=bytes(indices[i]|indices[i+1]<<4 for i in range(0,len(indices),2)) if p['image_type']==4 else indices
    result=bytearray(data[:64]+packed+data[64+p['image_bytes']:])
    if allow_palette_rgb:
        start=64+p['image_bytes']
        for i in range(count):
            # Same logical->stored mapping as export; do not match colours,
            # deduplicate entries or invert the lossy alpha preview.
            stored=(i&~24)|((i&8)<<1)|((i&16)>>1) if count==256 and p['clut_type']==3 else i
            result[start+stored*4:start+stored*4+3]=edited_rgb[i*3:i*3+3]
    assert len(result)==len(data)
    return bytes(result)


def bounded_read(path,limit):
    parent,name=fs.parent_fd(path)
    try:
        with fs.regular_at(parent,name) as stream:
            if os.fstat(stream.fileno()).st_size>limit:raise ValueError('input byte bound')
            result=stream.read(limit+1)
    finally:os.close(parent)
    if len(result)>limit:raise ValueError('input changed/bounds')
    return result


def publish(path,data):
    parent,name=fs.parent_fd(path)
    try:
        try:os.stat(name,dir_fd=parent,follow_symlinks=False)
        except FileNotFoundError:pass
        else:raise FileExistsError('output already exists')
        stage='.at1-indexed-'+secrets.token_hex(16)
        fs.write_new(parent,stage,data)
        fs.rename_new(parent,stage,name)
        os.fsync(parent)
    finally:os.close(parent)
    # Never remove a path on failure: another process may now own it.


def main(argv=None):
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('operation',choices=('export','import'))
    parser.add_argument('--baseline',type=Path,required=True)
    parser.add_argument('--png',type=Path)
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--confirm-baseline-sha256',help='Explicit original TIM2 digest when an editor stripped the PNG text marker')
    parser.add_argument('--allow-palette-rgb',action='store_true',help='Allow RGB palette edits; preserve original raw alpha and index identities')
    args=parser.parse_args(argv)
    if (args.operation=='import')!=(args.png is not None):parser.error('--png is required only for import')
    if args.operation!='import' and args.confirm_baseline_sha256 is not None:parser.error('--confirm-baseline-sha256 is import-only')
    if args.operation!='import' and args.allow_palette_rgb:parser.error('--allow-palette-rgb is import-only')
    try:
        baseline=bounded_read(args.baseline,MAX_BYTES)
        result=export_png(baseline) if args.operation=='export' else import_png(baseline,bounded_read(args.png,MAX_PNG),confirmed_baseline_sha256=args.confirm_baseline_sha256,allow_palette_rgb=args.allow_palette_rgb)
        publish(args.output,result)
    except (ValueError,OSError) as error:parser.exit(1,str(error)+'\n')
    return 0


if __name__=='__main__':raise SystemExit(main())
