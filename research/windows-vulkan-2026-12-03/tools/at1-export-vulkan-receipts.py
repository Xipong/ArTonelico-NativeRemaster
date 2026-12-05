"""Export Vulkan QPC receipts mapped by the PLAYER without synchronous CSV writes."""

import argparse
import csv
import mmap
from pathlib import Path
import struct


HEADER = struct.Struct('<IIIi')
ROW = struct.Struct('<qqIiI44s')
MAGIC = 0x31544152


def export(source, output):
    with source.open('rb') as binary, mmap.mmap(binary.fileno(), 0, access=mmap.ACCESS_READ) as data:
        magic, capacity, stride, count = HEADER.unpack_from(data)
        if magic != MAGIC or stride != ROW.size or len(data) != HEADER.size + capacity * stride:
            raise ValueError(f'{source}: invalid Vulkan timing format')
        if not 0 < count <= capacity:
            raise ValueError(f'{source}: invalid or truncated capture ({count} of {capacity})')
        rows = []
        for index in range(count):
            begin, end, tid, result, detail, name = ROW.unpack_from(data, HEADER.size + stride * index)
            api = name.split(b'\0', 1)[0].decode('ascii')
            if not tid or not 0 < begin <= end or not api.startswith('vk'):
                raise ValueError(f'{source}: uncommitted record {index}')
            rows.append((api, tid, begin, end, result, detail))
    with output.open('x', newline='', encoding='ascii') as file:
        writer = csv.writer(file)
        writer.writerow(('api', 'tid', 'begin_qpc', 'end_qpc', 'result', 'image'))
        writer.writerows(rows)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    export(args.source, args.output)
