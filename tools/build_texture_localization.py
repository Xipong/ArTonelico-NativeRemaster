#!/usr/bin/env python3
"""Author source-bound RU bitmap regions, BC3 DDS and honest CPU proof sheets.

Keys must be supplied by a bound native upload witness, never inferred from
resource names/TBP/decoded RGBA hashes. Full-level source-upload proof is NOT
proof of a game's current CLAMP/CLUT/caller UV or a 90-minute route.
"""
from __future__ import annotations
import argparse
from collections import Counter
import hashlib
import io
import json
from pathlib import Path
import re
import struct
import os
import shlex
import shutil
import subprocess
import sys
from PIL import Image, ImageDraw, ImageFont
import numpy as np
from extract_texture_localization import ELF_SHA256, decode_tm2, preview_rgba, sha

KEY = re.compile(r'[0-9a-f]+-[0-9a-f]+(?:-r\d+x\d+)?-[0-9a-f]{8}')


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
    block=128
    for y in range(0,image.height,4):
        for x in range(0,image.width,4):
            values=alpha[y:y+4,x:x+4].reshape(16)
            a0,a1=int(values.max()),int(values.min())
            palette=[a0,a1]+[((7-i)*a0+i*a1)//7 for i in range(1,7)] if a0>a1 else [a0]*8
            indices=np.abs(values[:,None]-np.array(palette)[None,:]).argmin(axis=1)
            packed=sum(int(v)<<(3*i) for i,v in enumerate(indices))
            data[block:block+8]=bytes((a0,a1))+packed.to_bytes(6,'little')
            block+=16
    if data[84:88]!=b'DXT5' or len(data)!=128+image.width*image.height:
        raise ValueError('encoder did not produce exact legacy BC3')
    return bytes(data)


def fit_text(text, fontpath, rect, scale, preferred=18, minimum=8, stroke=1):
    w,h=rect[2]*scale,rect[3]*scale
    for px in range(round(preferred*scale),round(minimum*scale)-1,-1):
        font=ImageFont.truetype(str(fontpath),px)
        spacing=0
        d=ImageDraw.Draw(Image.new('RGBA',(1,1)))
        box=d.multiline_textbbox((0,0),text,font=font,spacing=spacing,stroke_width=round(stroke*scale))
        if box[2]-box[0]<=w-2*scale and box[3]-box[1]<=h-2*scale:
            return font,box,spacing
    raise ValueError('text does not fit declared source rectangle: '+text)


def author(source, regions, fontpath, scale, style):
    if scale not in (1,2,4):raise ValueError('integer source scale only')
    master=source.resize((source.width*scale,source.height*scale),Image.Resampling.NEAREST)
    original=np.array(master)
    allowed=np.zeros((master.height,master.width),bool)
    transparent=Counter(p for p in source.get_flattened_data() if p[3]==0).most_common(1)[0][0]
    checks=[]
    for region in regions:
        x,y,w,h=region['rect']
        if min(x,y)<0 or min(w,h)<=0 or x+w>source.width or y+h>source.height:
            raise ValueError('region outside source')
        if allowed[y*scale:(y+h)*scale,x*scale:(x+w)*scale].any():
            raise ValueError('overlapping source text regions')
        allowed[y*scale:(y+h)*scale,x*scale:(x+w)*scale]=True
        master.paste(transparent,(x*scale,y*scale,(x+w)*scale,(y+h)*scale))
        stroke=region.get('stroke_width',1)
        font,box,spacing=fit_text(region.get('render',region['ru']),fontpath,region['rect'],scale,
            preferred=region.get('font_size',18),minimum=region.get('minimum_font_size',8),stroke=stroke)
        bx,by,bw,bh=box[0],box[1],box[2]-box[0],box[3]-box[1]
        pos=(x*scale+scale-bx,y*scale+(h*scale-bh)//2-by)
        if style=='ring':fill=(81,81,120,128);outline=(255,255,255,88)
        elif style=='map':fill=(65,55,140,128);outline=(255,255,255,128)
        elif style=='config':fill=(81,81,120,128);outline=(255,255,255,128)
        elif style=='wm':fill=(255,255,255,128);outline=(74,34,182,66)
        elif style=='wm_dim':fill=(185,186,244,128);outline=(1,1,1,128)
        elif style=='plain':fill=(255,255,255,128);outline=fill
        elif style=='battle':fill=(255,255,255,128);outline=(0,0,0,128)
        elif style=='battle_purple':fill=(248,231,255,128);outline=(52,1,214,127)
        elif style=='result':fill=(0,108,255,128);outline=(255,255,255,128)
        else:fill=(81,96,131,128);outline=(212,220,243,128)
        ImageDraw.Draw(master).multiline_text(pos,region.get('render',region['ru']),font=font,
            spacing=spacing,fill=fill,stroke_width=round(stroke*scale),stroke_fill=outline)
        checks.append(dict(ja=region['ja'],ru=region['ru'],rect=region['rect'],
            rendered_ru=region.get('render',region['ru']),stroke_width=stroke,
            native_font_px=font.size/scale,ink_size=[bw/scale,bh/scale],fits=True))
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
    catalog=json.loads((source_dir/'catalog.json').read_text())
    if catalog['elf_sha256']!=ELF_SHA256:raise ValueError('source catalog binding')
    witness=json.loads(Path(witness_path).read_text());keys={r['id']:r for r in witness['rows']}
    recipes=json.loads(Path(recipe_path).read_text())['assets']
    if not 1<=len(recipes)<=4096:raise ValueError('nonempty bounded asset recipes required')
    rows=[];checks=[]
    for recipe in recipes:
        subdir=recipe.get('source_subdir','')
        if subdir and not re.fullmatch('[A-Za-z0-9_-]+',subdir):raise ValueError('unsafe source subdirectory')
        source_base=source_dir/subdir
        local_catalog=json.loads((source_base/'catalog.json').read_text()) if subdir else catalog
        if local_catalog['elf_sha256']!=ELF_SHA256:raise ValueError('source subcatalog binding')
        rows_byid={r['id']:r for r in local_catalog['entries'] if r.get('status')=='decoded'}
        ident=recipe['id'];row=rows_byid[ident]
        raw=(source_base/row['source_tm2']).read_bytes()
        if sha(raw)!=row['decoded_sha256']:raise ValueError('source TIM2 drift')
        source,meta=decode_tm2(raw)
        witnessrow=keys.get(ident)
        if not witnessrow or witnessrow['source_sha256']!=sha(raw) or not KEY.fullmatch(witnessrow['key']):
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
        source_identities=dict(catalog_sha256=sha((source_dir/'catalog.json').read_bytes()),
            recipe_sha256=sha(Path(recipe_path).read_bytes()),key_witness_sha256=sha(Path(witness_path).read_bytes()),
            font_sha256=sha(Path(fontpath).read_bytes())),textures=rows)
    (output/'delivery'/'texture-localization.json').write_text(json.dumps(manifest,ensure_ascii=False,indent=2)+'\n')
    report=dict(format='at1-texture-localization-validation-v1',assets=len(rows),
        translated_regions=sum(len(r['text_regions']) for r in rows),dds='legacy BC3/DXT5 single base level',
        actual_gpu_or_game_run=False,actual_route_coverage=False,checks=checks)
    (output/'validation.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n')
    return report


def build_format_variants(source_dir, inventory_path, witness_path, base_delivery, runtime_dir, output):
    """Reuse authored DDS bytes at content-derived native indexed-family keys.

    This is a producer/consumer witness, not a claim about unobserved draws.
    Requires agent-storage for the disposable CPU compiler output; never builds
    or modifies the native game. The original delivery is strictly read-only.
    """
    source_dir, base_delivery, runtime_dir, output = map(Path, (source_dir, base_delivery, runtime_dir, output))
    if output.exists():
        raise ValueError('format-variant output must be fresh; preserve frozen packs')
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    project = Path(__file__).resolve().parents[1]
    helper = project/'tools/texture_localization_variants_cpu.cpp'
    gpu = runtime_dir/'runtime/src/gs/gpu'
    includes = (gpu, runtime_dir/'runtime/src', runtime_dir/'runtime/include', project/'src', project/'tests',
                project.parents[1]/'toolchains/ps2-native-deps/windows-x64/wgpu-native/include')
    binary = obj/'texture-format-keys'
    cmd = [*shlex.split(os.environ.get('CXX', 'clang++')), '-std=c++20', '-O1', '-DPS2_GPU',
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
        if sha(raw) != witness['source_sha256'] or sha(raw) != source_row['decoded_sha256']:
            raise ValueError('source TIM2 drift')
        data = (base_delivery/base['path']).read_bytes()
        if len(data) != base['size'] or sha(data) != base['sha256']:
            raise ValueError('authored DDS drift')
        # The helper validates the ORIGINAL header before permitting this family.
        family = (0x14, 0x24, 0x2c) if raw[35] == 4 else (0x13, 0x1b)
        asset = dict(id=ident, original_key=base['key'], source_sha256=sha(raw),
                     dds_sha256=sha(data), translated_regions=len(base['text_regions']), keys=[])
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
            records.append(dict(id=ident, psm=f'{psm:02x}', key=key, source_sha256=sha(raw),
                                stdout=stdout, stderr=stderr, actual_game_draw_observed=False))
            asset['keys'].append(key)
        assets.append(asset)
    counts = dict(unique_atlases=len(assets), translated_regions=sum(a['translated_regions'] for a in assets),
                  physical_dds_variants=len(rows), physical_dds_bytes=sum(r['size'] for r in rows))
    manifest.update(textures=rows, counts=counts, coverage_verified=False,
                    scope='source-bound authored atlases; content-derived T4/T4HL/T4HH or T8/T8H variants; RGBA32 CSM0 CSA0 CLUT, full level CLAMP0, no mips; 90-minute coverage unknown')
    manifest['source_identities'] = dict(manifest['source_identities'],
        base_manifest_sha256=sha((base_delivery/'texture-localization.json').read_bytes()),
        format_witness='native CPU upload/CLUT/hash; see authoring-root native-format-witness.json')
    (delivery/'texture-localization.json').write_text(json.dumps(manifest, ensure_ascii=False, indent=2)+'\n')
    report = dict(format='at1-texture-native-format-witness-v1', counts=counts, coverage_verified=False,
                  method='production native CPU upload -> coherent shadow -> CLUT -> key -> locale-only DDS readback; no GPU/game',
                  limitations='no unsupported CPSM16 conversion, CLAMP regions or mip guesses; only help-header draw is separately runtime-observed',
                  pipeline_sha256={str(p):sha(p.read_bytes()) for p in (
                      Path(__file__), helper, project/'tests/gpu_upload_batch_cpu.cpp',
                      gpu/'gpu.cpp', gpu/'at1_hd_textures.cpp', gpu/'replacement_stream.hpp')},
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
