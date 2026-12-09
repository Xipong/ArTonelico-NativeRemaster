#!/usr/bin/env python3
"""Lossless source-bound FP/TIM2 packages with a generated build manifest.

The default remains the byte-identical retail font slice. --root-name selects a
verified FP container; --include selects members without changing original IDs.
A non-default package requires --manifest-header and an explicit runtime rebuild.
AT1RES01 and the guest allocator/lifetime ABI remain unchanged.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import artonelico_resources as ar
import resource_profile as rp
from resource_profile import HEADER, ROW
import asset_registry as registry
import fnmatch

import at1_iso_root as iso

PROFILE = rp.load_profile()
DEFAULT_PACKAGE = PROFILE['default_package']
ELF_SHA256 = PROFILE['elf_sha256']
ELF_SIZE = PROFILE['elf_size']
PACK_SHA256 = DEFAULT_PACKAGE['pack_sha256']
BLOB_SHA256 = DEFAULT_PACKAGE['blob_sha256']
ROOT_ORDINAL, ROOT_TABLE_OFFSET = DEFAULT_PACKAGE['root_ordinal'], DEFAULT_PACKAGE['root_table_offset']
ROOT_SECTOR, ROOT_SIZE, INNER_TABLE_OFFSET = DEFAULT_PACKAGE['root_sector'], DEFAULT_PACKAGE['root_size'], DEFAULT_PACKAGE['inner_elf_offset']
MAX_BLOB_SIZE = rp.MAX_PACKAGE_BYTES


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
    rp.validate_elf(data, PROFILE)
    return data


def package_parts(selected, pack, *, root, root_ordinal, table_offset, elf_sha256, limit):
    """Produce the AT1RES01 index and decoded members from one named FP."""
    if not 1 <= len(selected) <= rp.MAX_ASSETS:
        raise ValueError('invalid selected resource count')
    rp.uint(root_ordinal, 'root ordinal')
    rp.uint(root.sector, 'root sector')
    rp.uint(table_offset, 'member table offset')
    rp.hash256(elf_sha256, 'ELF digest')
    ar.safe_name(root.name)
    if (not root.name.endswith('.fp') or len(pack) != root.size or
            not 1 <= len(pack) <= MAX_BLOB_SIZE or table_offset % 4):
        raise ValueError('invalid FP source extent/name/table')
    ar.validate_index([member for _, member in selected], len(pack))
    previous_ordinal = -1
    payloads, assets, names = [], [], set()
    end = HEADER.size + len(selected) * ROW.size
    for ordinal, (source_ordinal, member) in enumerate(selected):
        rp.uint(source_ordinal, 'source ordinal')
        if not previous_ordinal < source_ordinal < rp.MAX_ASSETS:
            raise ValueError('source ordinal order/range mismatch')
        previous_ordinal = source_ordinal
        if not member.name.endswith('.tm2.lzr'):
            raise ValueError('unsupported native resource format: ' + member.name)
        logical = ar.safe_name(member.name.removesuffix('.lzr'))
        if (len(member.name.encode('ascii')) >= 64 or len(logical.encode('ascii')) >= 64 or
                logical.casefold() in names):
            raise ValueError('overlong/ambiguous native resource name')
        names.add(logical.casefold())
        compressed = pack[member.offset:member.offset + member.size]
        decoded = ar.decompress_lzr(compressed, maximum_size=min(rp.MAX_ASSET_BYTES, limit - end))
        if len(decoded) < 4 or decoded[:4] != b'TIM2':
            raise ValueError('non-TIM2 payload')
        metadata = registry.tim2_metadata(decoded)
        if metadata['pixel_decode'] == 'unsupported':
            raise ValueError('unsupported native TIM2 envelope: ' + logical)
        payloads.append(decoded)
        assets.append(dict(ordinal=ordinal, source_ordinal=source_ordinal,
            asset_id=registry.asset_id(('RPK.BIN', root.name), member.name),
            original=member.name, logical=logical, sector=member.sector,
            compressed_size=member.size, decoded_size=len(decoded),
            payload_offset=end, compressed_sha256=sha(compressed), sha256=sha(decoded),
            gpu=dict(status='unresolved', keys=[])))
        end += len(decoded)
    record = dict(format='at1-native-resources-v1', elf_sha256=elf_sha256,
        pack_sha256=sha(pack), blob_sha256=None, blob_bytes=end, asset_count=len(assets), rpk_bytes_read=len(pack),
        root_ordinal=root_ordinal, root_name=root.name, root_sector=root.sector, root_size=root.size,
        inner_elf_offset=table_offset, assets=assets)
    index = rp.header(record) + b''.join(rp.row_bytes(row) for row in assets)
    digest = hashlib.sha256(index)
    for payload in payloads:
        digest.update(payload)
    record['blob_sha256'] = digest.hexdigest()
    return record, index, payloads


def encode_package(members, pack, references, *, root, root_ordinal, table_offset,
                   member_ordinals=None, elf_sha256=ELF_SHA256):
    """Build a packed resource only when its decoded members match the independent references."""
    if member_ordinals is None:
        member_ordinals = range(len(members))
    if len(member_ordinals) != len(members):
        raise ValueError('source ordinal count mismatch')
    record, index, payloads = package_parts(list(zip(member_ordinals, members)), pack,
        root=root, root_ordinal=root_ordinal, table_offset=table_offset, elf_sha256=elf_sha256, limit=MAX_BLOB_SIZE)
    references = plain(references)
    for row, decoded in zip(record['assets'], payloads):
        ref = plain(references / row['logical'])
        if ref.stat().st_size != len(decoded) or ref.read_bytes() != decoded:
            raise ValueError('independent TIM2 reference mismatch: ' + row['logical'])
    record['scope'] = 'verbatim TIM2 through existing guest allocation; GS consumers unchanged'
    return b''.join([index, *payloads]), record


def build(elf, rpk, references, *, root_name=None, includes=(), native_disc=None):
    data = bound_elf(elf)
    if (rpk is None) == (native_disc is None):
        raise ValueError('exactly one RPK or native disc source required')
    source = plain(native_disc if native_disc is not None else rpk)
    before = source.stat()
    reader = None
    try:
        rpk_start, rpk_size = 0, before.st_size
        if native_disc is not None:
            reader = iso.IsoReader(source)
            files = iso.root_files(reader)
            boot_start, boot_size, directory = files.get('SLPS_256.04', (0, 0, True))
            if directory or boot_size != len(data) or reader.read(boot_start, boot_size) != data:
                raise ValueError('native disc boot mismatch')
            rpk_start, rpk_size, directory = files.get('RPK.BIN', (0, 0, True))
            if directory or not rpk_size:
                raise ValueError('native disc RPK missing or invalid')

        default_package = root_name is None and not includes
        if default_package:
            # Preserve the bounded source read and exact shipped binary binding.
            root = ar.read_fp_index(data, ROOT_TABLE_OFFSET, 1, rpk_size)[0]
            if (root.name, root.sector, root.size) != (DEFAULT_PACKAGE['root_name'], ROOT_SECTOR, ROOT_SIZE):
                raise ValueError('root FP binding drift')
            members = ar.read_fp_index(data, INNER_TABLE_OFFSET, DEFAULT_PACKAGE['asset_count'], ROOT_SIZE)
            root_ordinal, table_offset = ROOT_ORDINAL, INNER_TABLE_OFFSET
        else:
            roots = ar.read_retail_index(data, rpk_size)
            chosen = [row for row in registry.fp_tables(data, roots, PROFILE)
                      if row[1].name == (root_name or DEFAULT_PACKAGE['root_name'])]
            if len(chosen) != 1:
                raise ValueError('FP root missing from source-bound descriptors')
            root_ordinal, root, _, table_offset, members = chosen[0]
        if root.size > MAX_BLOB_SIZE:
            raise ValueError('FP source exceeds bounded import size')
        selected = [(i, member) for i, member in enumerate(members)
                    if any(fnmatch.fnmatchcase(member.name, pattern)
                           for pattern in (includes or ('*.tm2.lzr',)))]
        if not selected:
            raise ValueError('no selected native TIM2 resources')
        if reader is None:
            with source.open('rb') as stream:
                stream.seek(root.offset)
                pack = stream.read(root.size)
        else:
            if root.offset > rpk_size or root.size > rpk_size - root.offset:
                raise ValueError('FP extent outside native disc RPK')
            pack = reader.read(rpk_start + root.offset, root.size)
        if len(pack) != root.size or (default_package and sha(pack) != PACK_SHA256):
            raise ValueError('FP bounded source length/SHA-256 drift')
        blob, receipt = encode_package([member for _, member in selected], pack, references,
            root=root, root_ordinal=root_ordinal, table_offset=table_offset,
            member_ordinals=[i for i, _ in selected])
        if default_package:
            if receipt['blob_sha256'] != BLOB_SHA256:
                raise ValueError('deterministic default blob binding drift')
            receipt['format'] = DEFAULT_PACKAGE['format']
        after = source.stat()
        if (before.st_size, before.st_mtime_ns, before.st_ino) != (after.st_size, after.st_mtime_ns, after.st_ino):
            raise ValueError('RPK changed during bounded read')
        if reader is not None:
            receipt['source_read'] = {
                'format': 'retail-iso-range-v1',
                'iso_logical_offset': rpk_start + root.offset,
                'bytes_read': len(pack),
                'boot_matches_verified_elf': True,
                'whole_disc_sha256_verified': False,
            }
        return blob, receipt

    finally:
        if reader is not None:
            reader.close()


def produce(elf, rpk, references, output, receipt, *, root_name=None, includes=(), manifest_header=None, native_disc=None):
    output, receipt = plain(output), plain(receipt)
    if output == receipt or output.exists() or receipt.exists():
        raise ValueError('fresh distinct output/receipt required')
    if (root_name is not None or includes) and manifest_header is None:
        raise ValueError('non-default package requires generated manifest header and rebuild')
    header = plain(manifest_header) if manifest_header is not None else None
    if header is not None and (header in (output, receipt) or header.exists()):
        raise ValueError('fresh distinct manifest header required')
    targets = [output, receipt] + ([header] if header is not None else [])
    if any(a != b and (a.is_relative_to(b) or b.is_relative_to(a)) for a in targets for b in targets):
        raise ValueError('resource outputs must not contain one another')
    profile_bytes = rp.DEFAULT_PROFILE.read_bytes()
    if rp.load_profile() != PROFILE:
        raise ValueError('resource profile changed after producer import')
    blob, evidence = build(elf, rpk, references, root_name=root_name, includes=includes, native_disc=native_disc)
    evidence['producer_sha256'] = sha(Path(__file__).read_bytes())
    evidence['resource_profile_sha256'] = sha(profile_bytes)
    generated_header = rp.manifest_header(evidence, PROFILE) if header else None
    if profile_bytes != rp.DEFAULT_PROFILE.read_bytes():
        raise ValueError('resource profile changed while producing package')
    payloads = [(output, blob), (receipt, (json.dumps(evidence, indent=2) + '\n').encode())]
    if header:
        payloads.append((header, generated_header.encode()))
    created = []
    try:
        for path, content in payloads:
            path.parent.mkdir(parents=True, exist_ok=True)
            with path.open('xb') as stream:
                created.append(path)
                stream.write(content)
    except BaseException:
        for path in reversed(created):
            path.unlink()
        raise
    return evidence


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('elf', 'references', 'output', 'receipt'):
        p.add_argument('--' + name, type=Path, required=True)
    source = p.add_mutually_exclusive_group(required=True)
    source.add_argument('--rpk', type=Path)
    source.add_argument('--native-disc', type=Path, help='original retail ISO containing the verified boot program and RPK')
    p.add_argument('--root-name', help='Exact FP container in source-bound ELF descriptors')
    p.add_argument('--include', action='append', default=[], help='Member glob; default *.tm2.lzr')
    p.add_argument('--manifest-header', type=Path, help='Fresh generated at1_resource_manifest.hpp')
    a = p.parse_args()
    print(json.dumps(produce(a.elf, a.rpk, a.references, a.output, a.receipt,
        root_name=a.root_name, includes=a.include, manifest_header=a.manifest_header, native_disc=a.native_disc)))


if __name__ == '__main__':
    main()
