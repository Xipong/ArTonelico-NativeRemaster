#!/usr/bin/env python3
"""Deterministic hand-authored cursor export; no generated/paid art dependency."""
from pathlib import Path
import argparse
import struct
import xml.etree.ElementTree as ET
from PIL import Image, ImageDraw

def build(source, output):
    root=ET.parse(source).getroot();output.mkdir(parents=True,exist_ok=True)
    images=[]
    for size in (32,48,64):
        scale=size*4/48
        image=Image.new('RGBA',(size*4,size*4))
        d=ImageDraw.Draw(image)
        for el in root:
            kind=el.tag.rsplit('}',1)[-1]
            if kind not in ('polygon','polyline'):continue
            pts=[tuple(float(v)*scale for v in pair.split(',')) for pair in el.attrib['points'].split()]
            fill=el.get('fill');stroke=el.get('stroke');width=max(1,round(float(el.get('stroke-width','1'))*scale))
            if kind=='polygon' and fill and fill!='none':d.polygon(pts,fill=fill)
            if stroke:d.line(pts+([pts[0]] if kind=='polygon' else []),fill=stroke,width=width,joint='curve')
        image=image.resize((size,size),Image.Resampling.LANCZOS)
        (output/f'at1-crystal-{size}.rgba').write_bytes(b'AT1CUR01'+struct.pack('<III',size,round(3*size/48),round(3*size/48))+image.tobytes())
        images.append(image)
    preview=Image.new('RGB',(640,240),'#192331');d=ImageDraw.Draw(preview)
    for i,bg in enumerate(('#192331','#e9edf2')):
        d.rectangle((i*320,0,i*320+319,239),fill=bg)
        for j,image in enumerate(images):
            preview.paste(image,(i*320+25+j*95,28),image)
        zoom=images[1].resize((144,144),Image.Resampling.NEAREST)
        preview.paste(zoom,(i*320+88,90),zoom)
    preview.save(output/'at1-crystal-preview.png')

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    build(Path(__file__).resolve().parents[1]/'assets/cursors/at1-crystal.svg',args.output)
