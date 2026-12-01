#!/usr/bin/env python3
"""Inspect accepted native sprite source values from AT1_ART_TRACE02.

The report describes source geometry and asset ownership. Source frames are
independent of presented images; this file does not establish pixel visibility.
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import json
import math
from pathlib import Path
import struct
import sys

PRODUCER_LIMIT=4096


@dataclass(frozen=True)
class Limits:
    max_rows:int=PRODUCER_LIMIT
    max_line_bytes:int=65536
    max_bytes:int=64*1024*1024

    def __post_init__(self):
        if any(type(value) is not int or value<1 for value in vars(self).values()):
            raise ValueError('trace limits must be positive integers')
        if self.max_rows>PRODUCER_LIMIT:raise ValueError('max_rows exceeds producer bound')


def uint(value,bits=64):
    if type(value) is not int or not 0<=value<1<<bits:raise ValueError(f'expected uint{bits}')
    return value


def vector(value,size,bits=32):
    if not isinstance(value,list) or len(value)!=size:raise ValueError(f'expected {size} values')
    return [uint(item,bits) for item in value]


def object_pairs(pairs):
    result={}
    for key,value in pairs:
        if key in result:raise ValueError('duplicate JSON key: '+key)
        result[key]=value
    return result


def decode(line):
    def invalid(value):raise ValueError('non-finite JSON value: '+value)
    row=json.loads(line,object_pairs_hook=object_pairs,parse_constant=invalid)
    if not isinstance(row,dict):raise ValueError('expected JSON object')
    return row


def sprite(row):
    topology=uint(row['topology'],3)
    count=2 if topology==6 else 4 if topology==4 else 0
    if not count or len(row['vertices'])!=count:raise ValueError('unsupported native sprite topology')
    if uint(row['context'],1)>1:raise ValueError('invalid native sprite context')
    for name in ('textured','fixed_uv','material_only'):
        if type(row[name]) is not bool:raise ValueError('expected boolean '+name)
    image=vector(row['image'],3,64);uint(image[1],32);uint(image[2],32)
    vertices=[]
    for value in row['vertices']:
        xyz=vector(value['xyz'],3);uint(xyz[0],16);uint(xyz[1],16)
        uv=vector(value['uv'],2,14)
        bits=vector(value['stq_bits'],3)
        stq=[struct.unpack('<f',struct.pack('<I',item))[0] for item in bits]
        if not all(math.isfinite(item) for item in stq):raise ValueError('non-finite native texture coordinate')
        vertices.append(dict(xyz=xyz,uv=uv,rgba=uint(value['rgba'],32),stq=stq,fog=uint(value['fog'],8)))
    x=[(v['xyz'][0]-1728*16)/16 for v in vertices]
    y=[(v['xyz'][1]-1824*16)/16 for v in vertices]
    u=[v['uv'][0]/16 for v in vertices];v=[v['uv'][1]/16 for v in vertices]
    return dict(source_frame=uint(row['source_frame']),sequence=uint(row['sequence']),
        sprite=uint(row['sprite'],32),part=uint(row['part'],32),
        part_ordinal=row['part_ordinal'],part_count=row['part_count'],part_wh=row['part_wh'],
        topology='rectangle' if topology==6 else 'strip',image=image,surface=uint(row['surface']),
        material_only=row['material_only'],vertices=vertices,
        source_bounds=[min(x),min(y),max(x),max(y)],uv_texel_bounds=[min(u),min(v),max(u),max(v)])


def analyze(path,limits=Limits()):
    path=Path(path);rows=[];header=None;footer=None;issues=[];total=0
    with path.open('rb') as stream:
        number=0
        while line:=stream.readline(limits.max_line_bytes+1):
            number+=1;total+=len(line)
            if total>limits.max_bytes:raise ValueError('trace exceeds byte limit')
            if len(line)>limits.max_line_bytes:raise ValueError('trace line exceeds byte limit')
            row=decode(line)
            if not header:
                if row.get('type')!='header' or row.get('format')!='AT1_ART_TRACE02':
                    raise ValueError('expected AT1_ART_TRACE02 native source header')
                if row.get('record_limit')!=PRODUCER_LIMIT:raise ValueError('unsupported producer limit')
                first,last=uint(row['first']),uint(row['last'])
                if first>last:raise ValueError('invalid source frame interval')
                header=row;continue
            if footer:raise ValueError('records follow trace footer')
            if row.get('type')=='end':
                if uint(row['records'])!=len(rows):raise ValueError('footer count differs from source records')
                footer=row;continue
            if row.get('type')!='sprite':raise ValueError('unknown native trace record')
            if len(rows)>=limits.max_rows:raise ValueError('trace exceeds record limit')
            value=sprite(row)
            if value['sequence']!=len(rows)+1:raise ValueError('nonconsecutive source sequence')
            if not first<=value['source_frame']<=last:raise ValueError('source frame outside declared interval')
            rows.append(value)
    if not header:raise ValueError('empty native trace')
    if not footer:issues.append('trace has no closing receipt')
    return dict(format='AT1_NATIVE_ART_REPORT01',input=dict(path=str(path),bytes=total,header=header,footer=footer),
        sprites=rows,issues=issues,summary=dict(records=len(rows),
        image_owners=len({tuple(row['image']) for row in rows if row['image'][0]}),
        source_frames=len({row['source_frame'] for row in rows})),
        coverage_complete=False,pixel_visibility='not measured',presented_image_binding='not measured')


def main(argv=None):
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('art',type=Path)
    parser.add_argument('--json',type=Path)
    args=parser.parse_args(argv)
    try:
        report=analyze(args.art)
        if args.json:args.json.write_text(json.dumps(report,indent=2)+'\n')
        else:print(json.dumps(report,indent=2))
        return 0
    except (OSError,ValueError,KeyError,TypeError) as error:
        print(f'inspect_art_trace: {error}',file=sys.stderr);return 1


if __name__=='__main__':raise SystemExit(main())
