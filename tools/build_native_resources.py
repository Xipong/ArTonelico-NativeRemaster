#!/usr/bin/env python3
"""Lossless, source-bound nine-font slice; never hashes/copies the whole RPK.

AT1RES01 is NOT a disc image: 128-byte LE header, nine 224-byte ordinal
records and verbatim decoded TIM2 payloads. All offsets are absolute blob offsets.
Only the pinned retail ELF and the 43008-byte fpack/font.fp extent are admitted.
Output and receipt must be fresh, owned paths; no original bytes in source control.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import struct
import artonelico_resources as ar

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
ELF_SIZE = 9974324
PACK_SHA256 = '7f3c4a8d316ee10c0524a220a26594274c54286eb8ae95bf1b37f67d77630017'
BLOB_SHA256 = 'b743513dafc1b53a23cd0bc374d7ff2d274bd7a60b595c70ac8589c5878d0071'
ROOT_ORDINAL, ROOT_TABLE_OFFSET = 2508, 3076888
ROOT_SECTOR, ROOT_SIZE, INNER_TABLE_OFFSET = 633430, 43008, 0x2ff920
HEADER = struct.Struct('<8s10I32s32s16s')
ROW = struct.Struct('<64s64s6I32s32s8s')
MAX_BLOB_SIZE = 1 << 20


def sha(data):
    return hashlib.sha256(data).hexdigest()


def plain(path):
    path = Path(path).absolute()
    if any(p.is_symlink() for p in (path, *path.parents)):
        raise ValueError('symlink path refused: ' + str(path))
    return path


def bound_elf(path):
    path = plain(path)
    if path.stat().st_size != ELF_SIZE:
        raise ValueError('unsupported ELF size')
    data = path.read_bytes()
    if sha(data) != ELF_SHA256:
        raise ValueError('unsupported ELF SHA-256')
    return data


def build(elf, rpk, references):
    data = bound_elf(elf)
    # One evidenced root triple, not discovery/audit of 2805 resources.
    root = ar.read_fp_index(data, ROOT_TABLE_OFFSET, 1, plain(rpk).stat().st_size)[0]
    if (root.name, root.sector, root.size) != ('fpack/font.fp', ROOT_SECTOR, ROOT_SIZE):
        raise ValueError('root FP binding drift')
    members = ar.read_fp_index(data, INNER_TABLE_OFFSET, 9, ROOT_SIZE)
    before = plain(rpk).stat()
    with plain(rpk).open('rb') as stream:
        stream.seek(ROOT_SECTOR * ar.SECTOR)
        pack = stream.read(ROOT_SIZE)
    if len(pack) != ROOT_SIZE or sha(pack) != PACK_SHA256:
        raise ValueError('font.fp bounded source SHA-256 drift')
    records, payload, assets = [], bytearray(), []
    payload_start = HEADER.size + len(members) * ROW.size
    for ordinal, member in enumerate(members):
        if not member.name.endswith('.tm2.lzr'):
            raise ValueError('unexpected source member suffix')
        logical = member.name.removesuffix('.lzr')
        compressed = pack[member.offset:member.offset + member.size]
        decoded = ar.decompress_lzr(compressed, maximum_size=65536)
        # Independent existing extraction, not decoded bytes from this producer.
        ref = plain(plain(references) / logical)
        if ref.stat().st_size != len(decoded) or ref.read_bytes() != decoded:
            raise ValueError('independent TIM2 reference mismatch: ' + logical)
        if decoded[:4] != b'TIM2':
            raise ValueError('non-TIM2 payload')
        offset = payload_start + len(payload)
        records.append(ROW.pack(member.name.encode(), logical.encode(), ordinal,
            member.sector, member.size, len(decoded), offset, 0,
            hashlib.sha256(compressed).digest(), hashlib.sha256(decoded).digest(), bytes(8)))
        payload.extend(decoded)
        assets.append(dict(ordinal=ordinal, original=member.name, logical=logical,
            sector=member.sector, compressed_size=member.size, decoded_size=len(decoded),
            payload_offset=offset, compressed_sha256=sha(compressed), sha256=sha(decoded)))
    blob = HEADER.pack(b'AT1RES01', 1, 9, ROW.size, HEADER.size, payload_start,
        payload_start + len(payload), ROOT_ORDINAL, ROOT_SECTOR, ROOT_SIZE,
        INNER_TABLE_OFFSET, bytes.fromhex(ELF_SHA256), bytes.fromhex(PACK_SHA256), bytes(16))
    blob += b''.join(records) + payload
    if len(blob) > MAX_BLOB_SIZE or sha(blob) != BLOB_SHA256:
        raise ValueError('deterministic nine-font blob binding drift')
    after = plain(rpk).stat()
    if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
        raise ValueError('RPK changed during bounded read')
    return blob, dict(format='at1-native-font-resources-v1', elf_sha256=ELF_SHA256,
        pack_sha256=PACK_SHA256, blob_sha256=sha(blob), blob_bytes=len(blob),
        rpk_bytes_read=ROOT_SIZE, root_ordinal=ROOT_ORDINAL, root_name=root.name,
        root_sector=ROOT_SECTOR, root_size=ROOT_SIZE, inner_elf_offset=INNER_TABLE_OFFSET,
        assets=assets, scope='verbatim TIM2; no palette/alpha/geometry changes; not whole-engine native')


def produce(elf, rpk, references, output, receipt):
    output, receipt = plain(output), plain(receipt)
    if output == receipt or output.exists() or receipt.exists():
        raise ValueError('fresh distinct output/receipt required')
    blob, evidence = build(elf, rpk, references)
    evidence['producer_sha256'] = sha(Path(__file__).read_bytes())
    output.parent.mkdir(parents=True, exist_ok=True)
    receipt.parent.mkdir(parents=True, exist_ok=True)
    with output.open('xb') as stream:
        stream.write(blob)
    with receipt.open('x', encoding='utf-8') as stream:
        json.dump(evidence, stream, indent=2)
        stream.write('\n')
    return evidence


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('elf', 'rpk', 'references', 'output', 'receipt'):
        p.add_argument('--' + name, type=Path, required=True)
    a = p.parse_args()
    print(json.dumps(produce(a.elf, a.rpk, a.references, a.output, a.receipt)))


if __name__ == '__main__':
    main()
