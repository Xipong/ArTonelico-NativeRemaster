#!/usr/bin/env python3
"""Source-derived resource identities and bounded import metadata.

Reuses the existing RPK/ELF, FP and LZR readers. Original IDs/ordinals are kept;
logical IDs do not depend on a mutable content hash or an observed VRAM address.
No renderer association is inferred from an equal name or texture hash.
"""
from __future__ import annotations
from dataclasses import dataclass
import json
from pathlib import Path
import struct
import artonelico_resources as ar
import resource_profile as rp

FORMAT = 'at1-asset-registry-v1'
MAX_DECODED = 16 << 20


def asset_id(container_path: tuple[str, ...], logical_name: str) -> str:
    """Source-coordinate identity: same path survives repacking or byte edits.

    Include archive ancestry: equal names in different FP archives are distinct.
    Full SHA-256 avoids truncation/collision policy and is not a texture key.
    """
    for path in (*container_path, logical_name):
        ar.safe_name(path)
    canonical = json.dumps(['at1-resource-path-v1', list(container_path), logical_name],
                           ensure_ascii=True, separators=(',', ':')).encode('ascii')
    return 'at1:' + ar.digest(canonical)


@dataclass(frozen=True)
class AssetExtent:
    root: ar.Entry
    root_ordinal: int
    member: ar.Entry | None = None
    member_ordinal: int | None = None
    descriptor_offset: int | None = None
    member_table_offset: int | None = None

    @property
    def entry(self):
        return self.member if self.member is not None else self.root

    @property
    def offset(self):
        return self.root.offset + self.member.offset if self.member is not None else self.root.offset

    @property
    def containers(self):
        return ('RPK.BIN', self.root.name) if self.member is not None else ('RPK.BIN',)


def fp_tables(elf: bytes, roots: list[ar.Entry], profile: dict):
    """Follow the exact profile's FP descriptors; never scan for guessed tables."""
    image = rp.validate_elf(elf, profile)
    table = profile['fp_descriptors']
    table_offset = image.offset(table['address'], table['count'] * 12)
    by_name = {entry.name: (i, entry) for i, entry in enumerate(roots)}
    if len(by_name) != len(roots):
        raise ar.FormatError('duplicate FP root identity')
    seen = set()
    result = []
    for i in range(table['count']):
        at = table_offset + i * 12
        name_va, members_va, count = struct.unpack_from('<III', elf, at)
        try:
            name = ar.safe_name(image.cstring(name_va, 260)[:-1].decode('ascii'))
        except UnicodeDecodeError as exc:
            raise ar.FormatError('invalid FP descriptor name') from exc
        if name not in by_name or name in seen:
            raise ar.FormatError('missing/duplicate FP descriptor root: ' + name)
        seen.add(name)
        if count < 1 or count > rp.MAX_ASSETS:
            raise ar.FormatError('invalid FP member count')
        member_offset = image.offset(members_va, count * 12)
        ordinal, root = by_name[name]
        # Validate every name through the shared ELF mapper as well as the
        # common FP extent decoder. Neither BSS nor an overlapping mapping can
        # establish a source identity.
        for member in range(count):
            pointer, = struct.unpack_from('<I', elf, member_offset + member * 12)
            image.cstring(pointer, 260)
        members = ar.read_fp_index(elf, member_offset, count, root.size)
        result.append((ordinal, root, at, member_offset, members))
    return result


def extents(elf: bytes, roots: list[ar.Entry], profile: dict | None = None):
    values = [AssetExtent(entry, ordinal) for ordinal, entry in enumerate(roots)]
    if profile is not None:
        for ordinal, root, at, member_offset, members in fp_tables(elf, roots, profile):
            values.extend(AssetExtent(root, ordinal, member, i, at, member_offset)
                          for i, member in enumerate(members))
    return values


def tim2_metadata(data: bytes):
    """Inspect the confirmed TIM2 envelope; leave unsupported pixel layouts opaque.

    This inventories pictures/CLUT/mip metadata. It does not convert pixels, make
    an RGBA image, guess UVs or claim that a GPU key has been established.
    """
    if len(data) < 16 or data[:4] != b'TIM2':
        raise ar.FormatError('invalid TIM2 header')
    if data[4] not in (3, 4) or data[5] not in (0, 1):
        return {'format': 'TIM2', 'pixel_decode': 'unsupported', 'reason': 'version/alignment'}
    count = struct.unpack_from('<H', data, 6)[0]
    if count < 1 or count > (len(data) - 16) // 48:
        raise ar.FormatError('invalid TIM2 picture count')
    alignment = 16 if data[5] == 0 else 128
    cursor = (16 + alignment - 1) // alignment * alignment
    pictures = []
    for ordinal in range(count):
        if cursor + 48 > len(data):
            raise ar.FormatError('truncated TIM2 picture header')
        total, clut_bytes, image_bytes, header_bytes, colors = struct.unpack_from('<IIIHH', data, cursor)
        picture_format, mipmaps, clut_type, image_type = struct.unpack_from('<4B', data, cursor + 16)
        width, height = struct.unpack_from('<HH', data, cursor + 20)
        tex0, tex1 = struct.unpack_from('<QQ', data, cursor + 24)
        if (header_bytes < 48 or total < header_bytes or total != header_bytes + image_bytes + clut_bytes or
                total > len(data) - cursor or width == 0 or height == 0 or image_bytes == 0):
            raise ar.FormatError('invalid TIM2 picture bounds')
        pictures.append(dict(ordinal=ordinal, offset=cursor, size=total, width=width,
                             height=height, mipmaps=mipmaps, image_type=image_type,
                             clut_type=clut_type, clut_colors=colors, picture_format=picture_format,
                             image_bytes=image_bytes, clut_bytes=clut_bytes,
                             tex0=f'{tex0:016x}', tex1=f'{tex1:016x}'))
        cursor += total
        if ordinal + 1 < count:
            cursor = (cursor + alignment - 1) // alignment * alignment
    return {'format': 'TIM2', 'pictures': pictures, 'pixel_decode': 'not_requested'}


def describe(extent: AssetExtent, encoded: bytes, *, maximum_decoded=MAX_DECODED):
    entry = extent.entry
    logical = entry.name
    codec = 'identity'
    decoded = encoded
    status = 'raw'
    diagnostics = []
    if entry.name.endswith('.lzr'):
        codec = 'LZR'
        try:
            decoded = ar.decompress_lzr(encoded, maximum_size=maximum_decoded)
            logical = entry.name.removesuffix('.lzr')
            status = 'decoded'
        except ar.FormatError as exc:
            decoded = None
            status = 'malformed'
            diagnostics.append(str(exc))
    kind = 'opaque'
    metadata = None
    if decoded is not None and decoded.startswith(b'TIM2'):
        kind = 'texture'
        try:
            metadata = tim2_metadata(decoded)
        except ar.FormatError as exc:
            diagnostics.append(str(exc))
            metadata = {'format': 'TIM2', 'pixel_decode': 'malformed'}
    elif entry.name.endswith('.fp'):
        kind = 'container'
    elif logical.endswith('.evd'):
        # EVD reader remains the authority; suffix alone isn't a successful parse.
        try:
            evd = ar.parse_evd(decoded) if decoded is not None else None
            if evd is not None:
                kind = 'dialogue'
                metadata = {'format': 'EVD', 'records': len(evd.records)}
        except ar.FormatError as exc:
            diagnostics.append(str(exc))
    result = dict(asset_id=asset_id(extent.containers, entry.name), kind=kind,
        original_path=extent.root.name, archive_path=extent.member.name if extent.member else None,
        logical_name=logical, container_path=list(extent.containers),
        root_ordinal=extent.root_ordinal, member_ordinal=extent.member_ordinal,
        source=dict(byte_offset=extent.offset, size=len(encoded), sha256=ar.digest(encoded),
                    root_sector=extent.root.sector, root_size=extent.root.size,
                    member_sector=extent.member.sector if extent.member else None,
                    elf_table_offset=entry.table_offset,
                    fp_descriptor_offset=extent.descriptor_offset),
        decoded=dict(status=status, codec=codec, size=len(decoded) if decoded is not None else None,
                     sha256=ar.digest(decoded) if decoded is not None else None, parameters=metadata),
        gpu=dict(status='unresolved', keys=[], reason='no verified producer-to-GS association'),
        localization=dict(status='unresolved', records=[]), diagnostics=diagnostics)
    return result


def catalog(source: ar.Source, *, profile=None, prefixes=()):
    """Stream selected assets only; preserve original ordinals across selection."""
    elf = source.executable.read_bytes()
    if ar.digest(elf) != source.binding['elf_sha256']:
        raise ar.FormatError('ELF changed after index discovery')
    before = source.rpk.stat()
    assets = []
    ids = set()
    maximum_encoded = 64 << 20
    with source.rpk.open('rb') as stream:
        for extent in extents(elf, source.entries, profile):
            name = extent.entry.name
            if prefixes and not any(name.startswith(prefix) for prefix in prefixes):
                continue
            # Large container payloads are hashed in a streaming pass, not kept.
            if extent.entry.size > maximum_encoded:
                import hashlib
                h = hashlib.sha256()
                stream.seek(extent.offset)
                remaining = extent.entry.size
                while remaining:
                    block = stream.read(min(remaining, 1 << 20))
                    if not block:
                        raise ar.FormatError('truncated resource while cataloguing')
                    h.update(block)
                    remaining -= len(block)
                row = describe(extent, b'')
                row['source'].update(size=extent.entry.size, sha256=h.hexdigest())
                row['decoded'] = dict(status='not_imported', codec='unresolved', size=None,
                                      sha256=None, parameters=None, reason='encoded size limit')
                row['diagnostics'] = []  # no decoder ran on the omitted input
            else:
                stream.seek(extent.offset)
                encoded = stream.read(extent.entry.size)
                if len(encoded) != extent.entry.size:
                    raise ar.FormatError('truncated resource while cataloguing')
                row = describe(extent, encoded)
            if row['asset_id'] in ids:
                raise ar.FormatError('ambiguous logical asset identity')
            ids.add(row['asset_id'])
            assets.append(row)
    after = source.rpk.stat()
    if (before.st_size, before.st_mtime_ns, before.st_ino) != (after.st_size, after.st_mtime_ns, after.st_ino):
        raise ar.FormatError('RPK changed while cataloguing')
    return dict(format=FORMAT, schema_version=1, source_binding=source.binding,
        profile=profile['id'] if profile else None,
        root_index_evidence='RPK.ID/ELF cross-check' if source.id_sha256 else 'ELF structural discovery',
        fp_index_evidence='ELF hash-bound profile' if profile else 'not imported',
        assets=assets, counts=dict(assets=len(assets), gpu_resolved=0),
        scope='resource coordinates and lossless decode metadata; not a native rendering claim')
