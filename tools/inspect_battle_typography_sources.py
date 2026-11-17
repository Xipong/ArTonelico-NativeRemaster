#!/usr/bin/env python3
"""Read-only, metadata-only audit of the pinned JP battle typography sources."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import struct

ELF_SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
EXTENT_SHA = '2274371ef3cb1ed2f320950b87552738709c7bd284e5c0a2dce9097a8590a15e'
ATLAS = 'res/TIM/battle/AT_BATTLE.tm2'
NAME_UV = ((54,22),(54,40),(54,58),(118,22),(118,40),(118,58),(182,22),(182,40))

def require(condition, message):
    if not condition:
        raise ValueError(message)

def verify_manifest(manifest):
    require(manifest.get('elf_sha256') == ELF_SHA, 'manifest ELF identity mismatch')
    rows = [r for r in manifest.get('textures', [])
            if r.get('source', {}).get('root_ordinal') == 2355
            and r.get('source', {}).get('member_ordinal') == 11]
    require(bool(rows), 'battle atlas missing from localization manifest')
    for row in rows:
        source = row['source']
        for key, value in {'root_name':'fpack/battle.fp', 'member_name':ATLAS+'.lzr',
                           'extent_sha256':EXTENT_SHA,'extent_offset':1256851456,
                           'extent_size':10267}.items():
            require(source.get(key) == value, 'manifest source mismatch: '+key)
    return {'verified_source_identity': True, 'replacement_variants':len(rows),
            'original_pixels_verified':False}

def inspect(elf: bytes, manifest=None, original_extent: bytes | None = None):
    require(len(elf) == 9974324 and hashlib.sha256(elf).hexdigest() == ELF_SHA,
            'requires exact SLPS-25604 retail ELF')
    def values(address, fmt):
        # Offset is valid only for this exact hash, never generalized to another ELF.
        return struct.unpack_from(fmt, elf, address-0xff000)
    require(values(0x49c370,'<I')[0] == 785, 'atlas registry ID mismatch')
    pointer=values(0x49c378,'<I')[0]
    require(elf[pointer-0xff000:pointer-0xff000+len(ATLAS)+1] == ATLAS.encode()+b'\0',
            'atlas registry path mismatch')
    regions=[]
    for i,(x,y) in enumerate(NAME_UV):
        address=0x49d970+i*20
        require(values(address,'<10h') == (785,x,y,x+63,y+17,64,18,0,0,0),
                'battle name sprite mismatch')
        regions.append({'kind':'name','index':i,'address':hex(address),'rect':[x,y,64,18]})
    for label,address,rect in [('HP',0x49da10,(192,85,26,14)),('MP',0x49da24,(218,85,28,14))]:
        x,y,w,h=rect
        require(values(address,'<10h') == (785,x,y,x+w-1,y+h-1,w,h,0,0,0),
                'HP/MP sprite mismatch')
        regions.append({'kind':label,'address':hex(address),'rect':list(rect)})
    verified=False
    if original_extent is not None:
        require(len(original_extent)==10267 and hashlib.sha256(original_extent).hexdigest()==EXTENT_SHA,
                'original compressed atlas extent identity mismatch')
        verified=True
    return {'format':'at1-battle-typography-source-audit-v1','elf_sha256':ELF_SHA,
            'atlas_id':785,'atlas_path':ATLAS,'regions':regions,
            'localization_manifest':verify_manifest(manifest) if manifest is not None else None,
            'original_compressed_atlas_verified':verified,
            'original_atlas_decoded':False,'complete_font_identified':False,
            'live_game_validated':False,
            'scope':'Source rectangles are pre-rendered atlas sprites, not proof of a reusable font or Cyrillic coverage.'}

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--elf',type=Path,required=True)
    parser.add_argument('--localization-manifest',type=Path)
    parser.add_argument('--original-atlas-extent',type=Path)
    args=parser.parse_args()
    try:
        require(args.elf.stat().st_size==9974324, 'retail ELF size mismatch')
        if args.original_atlas_extent:
            require(args.original_atlas_extent.stat().st_size==10267, 'original extent size mismatch')
        if args.localization_manifest:
            require(args.localization_manifest.stat().st_size<=8*1024*1024, 'manifest too large')
        report=inspect(args.elf.read_bytes(),
            json.loads(args.localization_manifest.read_text(encoding='utf-8')) if args.localization_manifest else None,
            args.original_atlas_extent.read_bytes() if args.original_atlas_extent else None)
    except (OSError, ValueError) as e:
        parser.exit(2,str(e)+'\n')
    print(json.dumps(report,indent=2,ensure_ascii=False))
if __name__=='__main__':main()
