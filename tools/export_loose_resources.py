#!/usr/bin/env python3
"""Stage optional retail TIM2 files for game-data/assets/loose-resources.

Reads only the verified title and battle FP extents, never modifies the RPK,
and writes no copy of the RPK or of either packed FP. No implicit edits.
"""
import argparse
from collections import Counter
import os
from pathlib import Path

import artonelico_resources as ar
import asset_registry as registry
from asset_filesystem import parent_fd, regular_at
from build_native_resources import PROFILE, ELF_SHA256, HEADER, ROW, bound_elf, sha
from edit_native_resources import header, row_bytes, json_bytes, publish
import resource_profile as rp

# Original packed extent and canonical reconstructed AT1RES01 digest.
ROOTS = {
    'fpack/battle.fp': ('d36f26989d9e97b7c802f0f4fdde8a861f47928dde9f84d5f09126535aa20e3f',
                        'bb4beb74d937886a6838fc6cd873bcc2b2316df85e71d42d91666a1b569443e0'),
    'fpack/title.fp': ('47ab83c93bb39b6809575354d40c9b4497a009a14eb75820244dc13844dbe4c4',
                       '16a1e949a8e2e91fada9a43d4211943ddfbc3490f1c3e8fea7d1dbb23dfdbb8a'),
}
MAX_PACKED = 1 << 20
MAX_DECODED = 2 << 20  # total, including indexes
MAX_MEMBERS = 32
BATTLE_ATLAS = 'res/TIM/battle/AT_BATTLE.tm2'
# Independent original-AOT leaf 0x1037bc reference, see docs/content/resources/native-resource-manifests.md.
BATTLE_ATLAS_SHA256 = '26ad39b9aec4b37b82a0bcdc2634e6e3a7bc44e8105af8e689f7af94b135469a'


def encode(root_ordinal, root, table, selected, pack, decoded_limit):
    if not 1 <= len(selected) <= MAX_MEMBERS:
        raise ValueError('invalid loose TIM2 selection count')
    end = HEADER.size + ROW.size * len(selected)
    payloads, assets = [], []
    for i, (source_ordinal, member) in enumerate(selected):
        logical = member.name.removesuffix('.lzr')
        encoded = pack[member.offset:member.offset + member.size]
        decoded = ar.decompress_lzr(encoded, maximum_size=decoded_limit - end)
        if registry.tim2_metadata(decoded)['pixel_decode'] == 'unsupported':
            raise ValueError('unsupported loose TIM2 envelope: ' + logical)
        digest = sha(decoded)
        if logical == BATTLE_ATLAS and digest != BATTLE_ATLAS_SHA256:
            raise ValueError('original AOT battle atlas reference mismatch')
        assets.append(dict(ordinal=i, source_ordinal=source_ordinal,
            asset_id=registry.asset_id(('RPK.BIN', root.name), member.name), original=member.name,
            logical=logical, sector=member.sector, compressed_size=member.size,
            decoded_size=len(decoded), payload_offset=end, compressed_sha256=sha(encoded),
            sha256=digest, gpu=dict(status='unresolved', keys=[])))
        payloads.append((root.name + '/' + logical, decoded))
        end += len(decoded)
    record = dict(format='at1-native-resources-v1', elf_sha256=ELF_SHA256,
        pack_sha256=sha(pack), blob_bytes=end, asset_count=len(assets), root_ordinal=root_ordinal,
        root_name=root.name, root_sector=root.sector, root_size=root.size,
        root_table_offset=root.table_offset, inner_elf_offset=table, assets=assets,
        rpk_bytes_read=len(pack), scope='original TIM2 bytes; no pixel conversion or edit')
    index = header(record) + b''.join(row_bytes(row) for row in assets)
    record['blob_sha256'] = sha(index + b''.join(data for _, data in payloads))
    rp.package_binding(record, PROFILE)
    return record, index, payloads


def snapshot(elf, rpk):
    boot = bound_elf(elf)
    parent, name = parent_fd(rpk)
    try:
        source = regular_at(parent, name)
    finally:
        os.close(parent)
    with source:
        before = os.fstat(source.fileno())
        roots = ar.read_elf_index(boot, before.st_size)
        tables = registry.fp_tables(boot, roots, PROFILE)
        chosen = {row[1].name: row for row in tables if row[1].name in ROOTS}
        if set(chosen) != set(ROOTS) or sum(row[1].size for row in chosen.values()) > MAX_PACKED:
            raise ValueError('loose FP sources missing/out of bound')
        # The loader takes a path, not a root. Prove uniqueness across the
        # full direct RPK and FP namespace (including a raw logical-name peer).
        names = Counter(row.name.lower().removesuffix('.lzr') for row in roots)
        names.update(member.name.lower().removesuffix('.lzr')
                     for _, _, _, _, members in tables for member in members)
        files, evidence, remaining = [], [], MAX_DECODED
        for root_name, (expected_fp, expected_blob) in ROOTS.items():
            ordinal, root, _, table, members = chosen[root_name]
            selected = [(i, m) for i, m in enumerate(members) if m.name.endswith('.tm2.lzr')]
            if any(names[m.name.lower().removesuffix('.lzr')] != 1 for _, m in selected):
                raise ValueError('ambiguous loose TIM2 name')
            pack = os.pread(source.fileno(), root.size, root.offset)  # no buffered read-ahead
            if len(pack) != root.size or sha(pack) != expected_fp:
                raise ValueError('original FP SHA-256 mismatch: ' + root_name)
            record, index, payloads = encode(ordinal, root, table, selected, pack, remaining)
            if record['blob_sha256'] != expected_blob:
                raise ValueError('reconstructed loose package binding mismatch: ' + root_name)
            evidence.append(dict(index_sha256=sha(index), package=record))
            files.extend([(root.name + '/index.at1res', index), *payloads])
            remaining -= record['blob_bytes']
        after = os.fstat(source.fileno())
        if (before.st_size, before.st_mtime_ns, before.st_ctime_ns) != (after.st_size, after.st_mtime_ns, after.st_ctime_ns):
            raise ValueError('RPK changed during bounded read')
    receipt = dict(format='at1-loose-resources-v1', elf_sha256=ELF_SHA256, rpk_size=before.st_size,
        rpk_bytes_read=sum(row['package']['rpk_bytes_read'] for row in evidence),
        payload_and_index_bytes=MAX_DECODED-remaining, whole_rpk_sha256_verified=False,
        original_aot_reference=BATTLE_ATLAS, roots=evidence)
    return files, receipt


def produce(elf, rpk, output):
    files, receipt = snapshot(elf, rpk)
    publish(output, [*files, ('loose-resource-receipt.json', json_bytes(receipt))], prefix='.at1-loose-')
    return receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('elf', 'rpk', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    args = parser.parse_args()
    try:
        evidence = produce(args.elf, args.rpk, args.output)
    except (ValueError, OSError) as error:
        parser.exit(1, f'{error}\n')
    print(f"Staged {sum(root['package']['asset_count'] for root in evidence['roots'])} TIM2 files; "
          f"{evidence['payload_and_index_bytes']} payload/index bytes from "
          f"{evidence['rpk_bytes_read']} RPK bytes. See loose-resource-receipt.json.")


if __name__ == '__main__':
    main()
