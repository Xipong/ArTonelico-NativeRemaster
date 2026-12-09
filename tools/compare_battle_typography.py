#!/usr/bin/env python3
"""Local metadata-only comparison; never exports original atlas pixels."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
from at1_tim2 import indexed_picture, unpack_indices
from artonelico_resources import decompress_lzr

EXTENT_SHA = '2274371ef3cb1ed2f320950b87552738709c7bd284e5c0a2dce9097a8590a15e'
NAME_UV = ((54, 22), (54, 40), (54, 58), (118, 22), (118, 40), (118, 58), (182, 22), (182, 40))

def require(value, message):
    if not value: raise ValueError(message)

def decode_linear_indexed(data, *, max_palette_alpha=128):
    """Strict linear T4/CLUT16 or T8/CSM1 CLUT256 RGBA32 TIM2 subset."""
    p, raw, palette = indexed_picture(data)
    width, height = p['width'], p['height']
    tex0 = int(p['tex0'], 16)
    packed = p['image_type'] == 4
    header = p['size'] - p['clut_bytes'] - p['image_bytes']
    require(p['offset'] + p['size'] == len(data) and header % 16 == 0
            and width * height % 2 == 0 and p['picture_format'] == 0 and p['clut_type'] == 3
            and (tex0 >> 20 & 63) == (20 if packed else 19) and (tex0 >> 51 & 0x3ff) == 0,
            'unsupported GS indexed texture layout')
    require(all(c[3] <= max_palette_alpha for c in palette), 'unsupported source alpha domain')
    rgba = bytearray()
    for index in unpack_indices(raw, packed):
        rgba.extend(palette[index])
    return bytes(rgba), width, height


def measure(rgba,width,height,scale=1,threshold=8):
    require(scale in (1,2,4) and 0<width<=4096 and 0<height<=4096 and
            width%scale==0 and height%scale==0 and len(rgba)==width*height*4,'RGBA bounds/scale')
    require(1<=threshold<=128,'alpha threshold')
    left,top,right,bottom=width,height,-1,-1
    mass=cx=cy=0.0;count=0
    for y in range(height):
        for x in range(width):
            alpha=rgba[(y*width+x)*4+3]
            require(alpha<=128,'RGBA must use GS alpha0..128, not display alpha255')
            if alpha<threshold:continue
            left=min(left,x);right=max(right,x);top=min(top,y);bottom=max(bottom,y)
            mass+=alpha/128;cx+=(x+.5)*alpha/128;cy+=(y+.5)*alpha/128;count+=1
    if not count:return {'empty':True,'box':[width/scale,height/scale]}
    return {'empty':False,'box':[width/scale,height/scale],
            'ink_bounds':[left/scale,top/scale,(right+1)/scale,(bottom+1)/scale],
            'ink_size':[(right-left+1)/scale,(bottom-top+1)/scale],
            'centroid':[cx/mass/scale,cy/mass/scale],
            'alpha_area':mass/(scale*scale),'coverage':count/(width*height)}

def crop(rgba,width,height,rect):
    x,y,w,h=rect
    require(x>=0 and y>=0 and w>0 and h>0 and x+w<=width and y+h<=height,'crop bounds')
    return b''.join(rgba[((y+row)*width+x)*4:((y+row)*width+x+w)*4] for row in range(h))

def compare(original,native):
    if original['empty'] or native['empty']:return {'comparable_ink':False}
    return {'comparable_ink':True,
            'ink_size_delta':[native['ink_size'][i]-original['ink_size'][i] for i in (0,1)],
            'centroid_delta':[native['centroid'][i]-original['centroid'][i] for i in (0,1)],
            'note':'Different scripts/words may legitimately differ; this is not a similarity score or a baseline estimate.'}

def bounded_read(path,maximum):
    with path.open('rb') as stream:
        data=stream.read(maximum+1)
    require(len(data)<=maximum,'input file exceeds bound')
    return data

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--original-atlas-extent',type=Path,required=True)
    p.add_argument('--native-names',type=Path,required=True,help='directory containing name-0.rgba through name-7.rgba, 256x72 RGBA8 with GS alpha')
    p.add_argument('--alpha-threshold',type=int,default=8)
    args=p.parse_args()
    try:
        encoded=bounded_read(args.original_atlas_extent,10267)
        require(len(encoded)==10267 and hashlib.sha256(encoded).hexdigest()==EXTENT_SHA,'original atlas extent SHA/size mismatch')
        rgba,w,h=decode_linear_indexed(decompress_lzr(encoded,maximum_size=2*1024*1024))
        require((w,h)==(256,128),'original battle atlas dimensions')
        rows=[]
        for i,(x,y) in enumerate(NAME_UV):
            original=measure(crop(rgba,w,h,(x,y,64,18)),64,18,threshold=args.alpha_threshold)
            native=measure(bounded_read(args.native_names/f'name-{i}.rgba',256*72*4),256,72,4,args.alpha_threshold)
            rows.append({'index':i,'original':original,'native':native,'delta':compare(original,native)})
        hpmp={name:measure(crop(rgba,w,h,rect),rect[2],rect[3],threshold=args.alpha_threshold)
              for name,rect in [('HP',(192,85,26,14)),('MP',(218,85,28,14))]}
        heights=[r['native']['ink_size'][1] for r in rows if not r['native']['empty']]
        report={'format':'at1-battle-typography-metrics-v1','original_extent_sha256':EXTENT_SHA,
                'threshold_alpha128':args.alpha_threshold,'names':rows,'original_hp_mp':hpmp,
                'native_name_height_range':[min(heights),max(heights)] if heights else None,
                'live_game_validated':False,'font_identity_established':False,
                'limitations':['Metrics include fill/outline/shadow above threshold.',
                               'Glyph baseline cannot be recovered from flattened alpha alone.',
                               'This does not prove identical typography or correct in-game positioning.']}
    except (OSError,ValueError) as e:p.exit(2,str(e)+'\n')
    print(json.dumps(report,indent=2,ensure_ascii=False,allow_nan=False))
if __name__=='__main__':main()

