#!/usr/bin/env python3
"""Compare a private direct T8 or decoded-cache witness with independent TIM2 bytes.

A byte match is diagnostic evidence for precisely the sampled readers, not
admission to remove a command or attest the supplied asset's live generation.
In DM02 the current raw latch is diagnostic only: it did not necessarily
produce the selected cached RGBA image and may be read separately by the PC mirror.
"""
import argparse
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import struct

TEXELS = 128*128
CACHED_WORDS = 8 << 20
DECODED_WORDS = 4 << 20


@dataclass(frozen=True)
class Sample:
    setup: int
    slot: int
    command: int
    tbp: int
    scale: int
    snapshot: tuple[int,int]
    sampler: tuple[int,...]
    packed: bytes
    clut: bytes
    decoded_rgba: bytes = b''


@dataclass(frozen=True)
class Submission:
    serial: int
    source: int
    marker: int
    ee: int
    samples: tuple[Sample,...]
    version: int = 1


def read(path: Path) -> Submission:
    limit = 48+4*(192+TEXELS*25+1024)+8
    with path.open('rb') as file:
        data = file.read(limit+1)
    version = {b'AT1DM01\0':1, b'AT1DM02\0':2}.get(data[:8])
    if len(data)<48 or len(data)>limit or not version or data[-8:]!=b'AT1DMEND':
        raise ValueError('not a complete bounded direct material witness')
    count,requested,serial,source,marker,ee = struct.unpack_from('<II4Q',data,8)
    if not 1<=count==requested<=4 or not serial:
        raise ValueError('no complete roster of mapped readers')
    at = 48
    samples = []
    for _ in range(count):
        if at+192>len(data)-8:
            raise ValueError('truncated reader')
        setup,slot,command,tbp,scale,lo,hi,n,*s = struct.unpack_from('<48I',data,at)
        at += 192
        payload = TEXELS*(scale*scale if version==1 else 4)
        if (not 1<=scale<=5 or n!=payload+1024 or at+n>len(data)-8 or command==0xffffffff or
                not 0<=lo<=hi<=1048576 or tbp>16320 or not s[0]&2 or s[7]&0x0a000000 or
                s[12:18]!=[tbp,2,0x13,0x707,0,0] or s[22]!=slot or slot>=2048 or
                s[25:30]!=[tbp*256,1,20480,0x367,255]):
            raise ValueError('unsupported reader encoding')
        limit_words = CACHED_WORDS if s[24]<CACHED_WORDS else CACHED_WORDS+DECODED_WORDS
        if not (s[24]==0xffffffff if version==1 else s[24]<=limit_words-TEXELS):
            raise ValueError('invalid reader decode offset')
        image = data[at:at+payload]
        samples.append(Sample(setup,slot,command,tbp,scale,(lo,hi),tuple(s),
                              image if version==1 else b'',data[at+payload:at+n],image if version==2 else b''))
        at += n
    if at!=len(data)-8 or len({s.setup for s in samples})!=len(samples):
        raise ValueError('trailing data or duplicate setup')
    return Submission(serial,source,marker,ee,tuple(samples),version)


def t8_offset(x: int,y: int) -> int:
    """T8 byte address relative to the two contiguous 128x64 GS pages."""
    bx,by = x>>4,(y>>4)&3
    block = (bx&1)|((by&1)<<1)|((bx&2)<<1)|((by&2)<<2)|((bx&4)<<2)
    column = (y>>2)&3
    lane = (x&1)|((x&6)<<1)|((y&1)<<1)
    word = lane ^ ((((y>>1)^column)&1)<<3)
    return (y>>6)*8192 + block*256 + column*64 + word*4 + ((x&8)>>2) + ((y>>1)&1)


def linear_lanes(sample: Sample) -> tuple[bytes,...]:
    if sample.decoded_rgba:
        raise ValueError('a decoded cache image does not contain packed T8 lanes')
    lanes = sample.scale**2
    offsets = [t8_offset(x,y) for y in range(128) for x in range(128)]
    return tuple(bytes(sample.packed[(a//4*lanes+k)*4+a%4] for a in offsets) for k in range(lanes))


def tim2(path: Path) -> tuple[bytes,bytes,str]:
    with path.open('rb') as file:
        b = file.read(65537)
    if len(b)<64 or len(b)>65536 or b[:4]!=b'TIM2' or b[4] not in (3,4) or b[5:8]!=b'\0\1\0':
        raise ValueError('expected one linear TIM2 picture')
    total,palette,pixels,header,entries = struct.unpack_from('<IIIHH',b,16)
    w,h,tex0,tex1 = struct.unpack_from('<HHQQ',b,36)
    if (len(b)!=16+total or total!=header+pixels+palette or palette!=1024 or pixels!=16384 or
            header<48 or header%16 or entries!=256 or (w,h)!=(128,128) or b[32:36]!=b'\0\1\3\5' or
            ((tex0>>20)&0x3fff)!=(0x13|(7<<6)|(7<<10)) or
            (tex0>>51)&0x3ff or tex1!=0x260):
        raise ValueError('expected T8/128x128/CT32 CSM1 CSA0 authored bilinear TIM2')
    start = 16+header
    idx = b[start:start+pixels]
    stored = b[start+pixels:]
    order = [(i&~24)|((i&8)<<1)|((i&16)>>1) for i in range(256)]
    return idx,b''.join(stored[i*4:i*4+4] for i in order),hashlib.sha256(b).hexdigest()


def different_words(a: bytes, b: bytes) -> int:
    return sum(x!=y for x,y in zip(struct.iter_unpack('<I',a),struct.iter_unpack('<I',b),strict=True))


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('binary',type=Path)
    p.add_argument('--tim2',type=Path,required=True,help='immutable RPK/lease source bytes, not a PNG or decoded RGBA')
    p.add_argument('--sha256',required=True,help='expected SHA-256 from the separate source receipt')
    args = p.parse_args()
    r = read(args.binary)
    idx,clut,digest = tim2(args.tim2)
    if args.sha256!=digest:
        p.error('source TIM2 SHA-256 does not match the independent receipt')
    rows = []
    expected = b''.join(clut[i*4:i*4+4] for i in idx) if r.version==2 else b''
    mismatch = False
    for s in r.samples:
        row: dict[str,object] = dict(setup=s.setup,slot=s.slot,command=s.command,tbp=s.tbp,scale=s.scale,snapshot=s.snapshot,
                                    bilinear=bool(s.sampler[0]&16384),texa_flags=s.sampler[0]&32768,texa=s.sampler[20])
        latch_mismatch = different_words(clut,s.clut)
        if r.version==1:
            indices_mismatch = [sum(a!=b for a,b in zip(idx,lane,strict=True)) for lane in linear_lanes(s)]
            row.update(indices_mismatch=indices_mismatch,clut_entries_mismatch=latch_mismatch,
                       packed_sha256=hashlib.sha256(s.packed).hexdigest(),clut_sha256=hashlib.sha256(s.clut).hexdigest())
            mismatch |= bool(latch_mismatch or any(indices_mismatch))
        else:
            pixels_mismatch = different_words(expected,s.decoded_rgba)
            row.update(decoded_offset_words=s.sampler[24],sampler_words=s.sampler,
                       decoded_pixels=TEXELS,decoded_pixels_mismatch=pixels_mismatch,
                       decoded_rgba_sha256=hashlib.sha256(s.decoded_rgba).hexdigest(),
                       current_latch_entries_mismatch=latch_mismatch,
                       current_latch_sha256=hashlib.sha256(s.clut).hexdigest())
            mismatch |= bool(pixels_mismatch)  # Not inferred from the concurrent latch.
        rows.append(row)
    report = dict(serial=r.serial,source=r.source,marker=r.marker,ee=r.ee,asset_sha256=digest,readers=rows)
    if r.version==2:
        report.update(schema='at1-decoded-material-v2',consumer='packed GS kRaster',
                      latch='concurrent raw CLUT; not the cache producer palette or a PC mirror witness')
    print(json.dumps(report,indent=2))
    if mismatch:
        raise SystemExit(1)


if __name__=='__main__':
    main()
