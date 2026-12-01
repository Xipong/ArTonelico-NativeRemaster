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
import struct
import artonelico_resources as ar
import resource_profile as rp
import asset_registry as registry
import fnmatch

# Exact adjacent modules, including for standalone spec import callers.
import importlib.util as _import_util


def _sibling(filename):
    spec = _import_util.spec_from_file_location('_resource_' + filename[:-3], Path(__file__).with_name(filename))
    module = _import_util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


_pak = _sibling('at1_pak.py')
_iso = _sibling('at1_iso_root.py')

PROFILE = rp.load_profile()
DEFAULT_PACKAGE = PROFILE['default_package']
ELF_SHA256 = PROFILE['elf_sha256']
ELF_SIZE = PROFILE['elf_size']
PACK_SHA256 = DEFAULT_PACKAGE['pack_sha256']
BLOB_SHA256 = DEFAULT_PACKAGE['blob_sha256']
ROOT_ORDINAL, ROOT_TABLE_OFFSET = DEFAULT_PACKAGE['root_ordinal'], DEFAULT_PACKAGE['root_table_offset']
ROOT_SECTOR, ROOT_SIZE, INNER_TABLE_OFFSET = DEFAULT_PACKAGE['root_sector'], DEFAULT_PACKAGE['root_size'], DEFAULT_PACKAGE['inner_elf_offset']
HEADER = struct.Struct('<8s10I32s32s16s')
ROW = struct.Struct('<64s64s6I32s32s8s')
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


def encode_package(members, pack, references, *, root, root_ordinal, table_offset,
                   member_ordinals=None, elf_sha256=ELF_SHA256):
    """Shared serializer: data-driven rows, one verified FP source, exact bytes.

    references contains independently extracted decoded payloads. It is required
    even for new selections; this producer never certifies itself by decoding a
    second copy with the same implementation.
    """
    if not 1 <= len(members) <= rp.MAX_ASSETS:
        raise ValueError('invalid selected resource count')
    rp.uint(root_ordinal, 'root ordinal')
    rp.uint(root.sector, 'root sector')
    rp.uint(table_offset, 'member table offset')
    rp.hash256(elf_sha256, 'ELF digest')
    ar.safe_name(root.name)
    if (not root.name.endswith('.fp') or len(pack) != root.size or
            not 1 <= len(pack) <= MAX_BLOB_SIZE or table_offset % 4):
        raise ValueError('invalid FP source extent/name/table')
    ar.validate_index(members, len(pack))
    if member_ordinals is None:
        member_ordinals = list(range(len(members)))
    if len(member_ordinals) != len(members):
        raise ValueError('source ordinal count mismatch')
    previous_ordinal = -1
    for source_ordinal in member_ordinals:
        rp.uint(source_ordinal, 'source ordinal')
        if not previous_ordinal < source_ordinal < rp.MAX_ASSETS:
            raise ValueError('source ordinal order/range mismatch')
        previous_ordinal = source_ordinal
    records, payload, assets = [], bytearray(), []
    names = set()
    payload_start = HEADER.size + len(members) * ROW.size
    for ordinal, (member, source_ordinal) in enumerate(zip(members, member_ordinals)):
        if not member.name.endswith('.tm2.lzr'):
            raise ValueError('unsupported native resource format: ' + member.name)
        logical = ar.safe_name(member.name.removesuffix('.lzr'))
        if (len(member.name.encode('ascii')) >= 64 or len(logical.encode('ascii')) >= 64 or
                logical.casefold() in names):
            raise ValueError('overlong/ambiguous native resource name')
        names.add(logical.casefold())
        compressed = pack[member.offset:member.offset + member.size]
        decoded = ar.decompress_lzr(compressed, maximum_size=rp.MAX_ASSET_BYTES)
        if len(decoded) < 4 or decoded[:4] != b'TIM2':
            raise ValueError('non-TIM2 payload')
        metadata = registry.tim2_metadata(decoded)
        if metadata['pixel_decode'] == 'unsupported':
            raise ValueError('unsupported native TIM2 envelope: ' + logical)
        ref = plain(plain(references) / logical)
        if ref.stat().st_size != len(decoded) or ref.read_bytes() != decoded:
            raise ValueError('independent TIM2 reference mismatch: ' + logical)
        offset = payload_start + len(payload)
        if offset + len(decoded) > MAX_BLOB_SIZE:
            raise ValueError('native resource package exceeds memory limit')
        records.append(ROW.pack(member.name.encode(), logical.encode(), ordinal,
            member.sector, member.size, len(decoded), offset, 0,
            hashlib.sha256(compressed).digest(), hashlib.sha256(decoded).digest(), bytes(8)))
        payload.extend(decoded)
        assets.append(dict(ordinal=ordinal, source_ordinal=source_ordinal,
            asset_id=registry.asset_id(('RPK.BIN', root.name), member.name),
            original=member.name, logical=logical, sector=member.sector,
            compressed_size=member.size, decoded_size=len(decoded),
            payload_offset=offset, compressed_sha256=sha(compressed), sha256=sha(decoded),
            gpu=dict(status='unresolved', keys=[])))
    blob = HEADER.pack(b'AT1RES01', 1, len(members), ROW.size, HEADER.size, payload_start,
        payload_start + len(payload), root_ordinal, root.sector, root.size,
        table_offset, bytes.fromhex(elf_sha256), hashlib.sha256(pack).digest(), bytes(16))
    blob += b''.join(records) + payload
    return blob, dict(format='at1-native-resources-v1', elf_sha256=elf_sha256,
        pack_sha256=sha(pack), blob_sha256=sha(blob), blob_bytes=len(blob),
        asset_count=len(members), rpk_bytes_read=len(pack), root_ordinal=root_ordinal,
        root_name=root.name, root_sector=root.sector, root_size=root.size,
        inner_elf_offset=table_offset, assets=assets,
        scope='verbatim TIM2 through existing guest allocation; GS consumers unchanged')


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
            reader = _pak.PakReader(source)
            files = _iso.root_files(reader)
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
            roots = ar.read_elf_index(data, rpk_size)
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
            if sha(blob) != BLOB_SHA256:
                raise ValueError('deterministic default blob binding drift')
            receipt['format'] = DEFAULT_PACKAGE['format']
        after = source.stat()
        if (before.st_size, before.st_mtime_ns, before.st_ino) != (after.st_size, after.st_mtime_ns, after.st_ino):
            raise ValueError('RPK changed during bounded read')
        if reader is not None:
            receipt['source_read'] = {
                'format': 'at1-native-disc-bounded-read-v1',
                'iso_logical_offset': rpk_start + root.offset,
                'bytes_read': len(pack),
                'boot_matches_verified_elf': True,
                'accessed_block_crc_checked': True,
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
    source.add_argument('--native-disc', type=Path, help='AT1PAK01 containing verified boot and RPK')
    p.add_argument('--root-name', help='Exact FP container in source-bound ELF descriptors')
    p.add_argument('--include', action='append', default=[], help='Member glob; default *.tm2.lzr')
    p.add_argument('--manifest-header', type=Path, help='Fresh generated at1_resource_manifest.hpp')
    a = p.parse_args()
    print(json.dumps(produce(a.elf, a.rpk, a.references, a.output, a.receipt,
        root_name=a.root_name, includes=a.include, manifest_header=a.manifest_header, native_disc=a.native_disc)))


if __name__ == '__main__':
    main()
