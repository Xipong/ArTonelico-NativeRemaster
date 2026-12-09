#!/usr/bin/env python3
"""Local metadata-only comparison; never exports original atlas pixels."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import struct
from artonelico_resources import decompress_lzr

EXTENT_SHA = '2274371ef3cb1ed2f320950b87552738709c7bd284e5c0a2dce9097a8590a15e'
NAME_UV = ((54, 22), (54, 40), (54, 58), (118, 22), (118, 40), (118, 58), (182, 22), (182, 40))

def require(value, message):
    if not value: raise ValueError(message)

def decode_linear_indexed(data, *, max_palette_alpha=128):
    """Strict linear T4/CLUT16 or T8/CSM1 CLUT256 RGBA32 TIM2 subset."""
    require(len(data)>=64 and data[:4]==b'TIM2', 'TIM2 header')
    require(data[4] in (3,4) and data[5]==0 and struct.unpack_from('<H',data,6)[0]==1,
            'unsupported TIM2 version/alignment/picture count')
    total,clut_size,image_size,header_size,colors=struct.unpack_from('<IIIHH',data,16)
    picture_format,mips,clut_type,image_type=struct.unpack_from('<4B',data,32)
    width,height=struct.unpack_from('<HH',data,36)
    tex0=struct.unpack_from('<Q',data,40)[0]
    require(0<width<=1024 and 0<height<=1024 and width*height%2==0, 'TIM2 dimensions')
    eight=image_type==5
    count=256 if eight else 16
    require(image_type in (4,5) and clut_type==3 and colors==count and clut_size==count*4 and
            picture_format==0 and mips==1 and (tex0>>20&63)==(19 if eight else 20) and
            (tex0>>51&15)==0 and (tex0>>55&1)==0 and (tex0>>56&31)==0,
            'unsupported indexed layout; do not guess swizzle or palette')
    require(header_size>=48 and header_size%16==0 and image_size==width*height//(1 if eight else 2) and
            total==header_size+image_size+clut_size and 16+total==len(data), 'TIM2 extents')
    image_start=16+header_size;palette_start=image_start+image_size
    palette=[data[palette_start+i*4:palette_start+i*4+4] for i in range(count)]
    require(all(p[3]<=max_palette_alpha for p in palette), 'unsupported source alpha domain')
    rgba=bytearray()
    for i in range(width*height):
        if eight:
            index=data[image_start+i]
            # Same CSM1 CT32 mapping as renderer.cpp::load_clut and the native HD
            # source matcher: the file stores a 16x16 CLUT, not index order.
            stored=(index&~0x18)|((index&8)<<1)|((index&16)>>1)
        else:
            byte=data[image_start+i//2];stored=(byte>>(4*(i%2)))&15
        rgba.extend(palette[stored])
    return bytes(rgba),width,height

def decode_linear_t4(data):
    # Preserve the old strict helper contract for callers that require T4.
    require(len(data)>=64 and data[35]==4, 'expected T4 image')
    return decode_linear_indexed(data)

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

