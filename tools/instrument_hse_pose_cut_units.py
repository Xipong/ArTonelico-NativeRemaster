#!/usr/bin/env python3
"""Private HSE leaf cutover overlay, from exact uncomposed retail AOT bytes.

The separate writer/flush overlays authenticate producer sites only. The
execution owner must install the ordered Feed, Dispatch and scene authority.
"""
import argparse
from hashlib import sha256
from pathlib import Path

ELF_PIN = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
UNIT_PIN = '558487100037d16ad62720edff311d2019a7a3d303c5327199f9893178f27818'
FLUSH_PIN = '06abfed48c662a9581a01357bb1438de9cd09e7cd3c10ece8559f9b9ef123883'
NS = 'ps2::at1_hse_pose_cut::'


def exact(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f'HSE leaf anchor drift: {old.strip()}')
    return text.replace(old, new, 1)


def label(pc):
    return f'\nL_{pc:08X}:\n'


def transform(raw, elf):
    if sha256(elf).hexdigest() != ELF_PIN or sha256(raw).hexdigest() != UNIT_PIN:
        raise ValueError('unsupported HSE leaf ELF or AOT input')
    text = raw.decode('ascii')
    begin = text.index(label(0x126328))
    end = text.index(label(0x126f18), begin)
    leaf = text[begin:end]
    leaf = exact(leaf, label(0x126328), label(0x126328)+f'    {NS}entry(c);\n')
    leaf = exact(leaf, label(0x126ee4), label(0x126ee4)+f'    {NS}completion(c);\n')
    leaf = exact(leaf, label(0x126ea0), label(0x126ea0)+f'    {NS}appended(c);\n')
    ranges = ((label(0x126790),label(0x126abc),'false'),
              (label(0x126abc),label(0x126ea0),'true'))
    op = '    st64((c.r[13].w[0] + 8u), c.r[15].d[0]);\n'
    for lo, hi, rotated in ranges:
        start, stop = leaf.index(lo), leaf.index(hi)
        body = exact(leaf[start:stop],op,op.replace('c.r[15].d[0]',f'{NS}regs(c,c.r[15].d[0],{rotated})'))
        leaf = leaf[:start]+body+leaf[stop:]
    return ('#include "at1_hse_pose_cut.hpp"\n'+text[:begin]+leaf+text[end:]).encode('ascii')


def transform_flush(raw, elf):
    if sha256(elf).hexdigest() != ELF_PIN or sha256(raw).hexdigest() != FLUSH_PIN:
        raise ValueError('unsupported HSE flush ELF or AOT input')
    text = raw.decode('ascii')
    begin = text.index(label(0x10694c))
    end = text.index(label(0x106a0c), begin)
    call = 'if (depth < kMaxDepth) unit_008F(c, 239u, depth + 1u);'
    flush = exact(text[begin:end], call, 'if (depth < kMaxDepth) { '
                  'const ps2::at1_hse_pose_transfer::FlushSite at1_flush_site(c); '
                  'unit_008F(c, 239u, depth + 1u); }')
    return ('#include "at1_hse_pose_transfer.hpp"\n'+text[:begin]+flush+text[end:]).encode('ascii')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('input','elf','output'):
        p.add_argument('--'+name,required=True,type=Path)
    p.add_argument('--flush', action='store_true', help='instrument the ordinary DMA flush instead of the HSE leaf')
    a = p.parse_args()
    prepare = transform_flush if a.flush else transform
    data = prepare(a.input.read_bytes(),a.elf.read_bytes())
    with a.output.open('xb') as f:
        f.write(data)
    print(sha256(data).hexdigest(), a.output)


if __name__ == '__main__':
    main()
