#!/usr/bin/env python3
"""Explicit bounded TIM2 replacements; new outputs and reviewed rebuild required.

Source coordinates/compressed hashes describe the original ancestor, NOT a
claim that edited decoded bytes were decompressed from that ancestor.
"""
import argparse
import copy
import hashlib
import json
import os
from pathlib import Path
import secrets
import struct
import resource_profile as rp
import artonelico_resources as ar
from at1_tim2 import inspect_tim2
from asset_filesystem import directory_fd, parent_fd, regular_at, write_new, rename_new

FORMAT = 'at1-native-resources-edited-v1'
HEADER = struct.Struct('<8s10I32s32s16s')
ROW = struct.Struct('<64s64s6I32s32s8s')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def json_bytes(value):
    return (json.dumps(value, indent=2) + '\n').encode()


def envelope(payload):
    if not 16 <= len(payload) <= rp.MAX_ASSET_BYTES:
        raise ValueError('replacement TIM2 size bound')
    if inspect_tim2(payload)['pixel_decode'] == 'unsupported':
        raise ValueError('unsupported replacement TIM2 envelope')


def header(receipt):
    return HEADER.pack(b'AT1RES01', 1, receipt['asset_count'], ROW.size, HEADER.size,
        HEADER.size + ROW.size * receipt['asset_count'], receipt['blob_bytes'],
        receipt['root_ordinal'], receipt['root_sector'], receipt['root_size'],
        receipt['inner_elf_offset'], bytes.fromhex(receipt['elf_sha256']),
        bytes.fromhex(receipt['pack_sha256']), bytes(16))


def row_bytes(row):
    # Existing binary format admits printable ASCII names only.
    for key in ('original', 'logical'):
        if any(not 32 <= ord(c) <= 126 for c in row[key]):
            raise ValueError('resource name encoding')
    return ROW.pack(row['original'].encode('ascii'), row['logical'].encode('ascii'),
        row['ordinal'], row['sector'], row['compressed_size'], row['decoded_size'],
        row['payload_offset'], 0, bytes.fromhex(row['compressed_sha256']),
        bytes.fromhex(row['sha256']), bytes(8))


def validate_baseline(blob, receipt, profile):
    rp.validate_profile(profile)
    rp.package_binding(receipt, profile)
    if 'assets' not in receipt:
        raise ValueError('baseline requires full indexed producer receipt; regenerate original package')
    if len(blob) != receipt['blob_bytes'] or digest(blob) != receipt['blob_sha256']:
        raise ValueError('baseline blob size/digest mismatch')
    if blob[:HEADER.size] != header(receipt):
        raise ValueError('baseline header/receipt mismatch')
    payloads = []
    for i, row in enumerate(receipt['assets']):
        at = HEADER.size + i * ROW.size
        if blob[at:at + ROW.size] != row_bytes(row):
            raise ValueError('baseline index/receipt mismatch')
        at = row['payload_offset']; payload = blob[at:at + row['decoded_size']]
        if digest(payload) != row['sha256']:
            raise ValueError('baseline decoded payload mismatch')
        envelope(payload); payloads.append(payload)
    return payloads


def rebind(blob, receipt, profile, replacements, *, baseline_receipt_sha256,
           profile_sha256, producer_sha256):
    """Byte-only operation. Explicit metadata is consistency evidence, not trust."""
    payloads = validate_baseline(blob, receipt, profile)
    for value in (baseline_receipt_sha256, profile_sha256, producer_sha256):
        rp.hash256(value, 'edit input digest')
    pairs = list(replacements)
    if not 1 <= len(pairs) <= len(payloads):
        raise ValueError('explicit replacement count')
    seen = set(); changes = []
    for ordinal, payload in pairs:
        if type(ordinal) is not int or not 0 <= ordinal < len(payloads) or ordinal in seen:
            raise ValueError('duplicate/unknown replacement ordinal')
        seen.add(ordinal); envelope(payload)
        before = payloads[ordinal]
        if before == payload:
            raise ValueError('replacement does not change payload')
        changes.append(dict(ordinal=ordinal, before_sha256=digest(before), before_bytes=len(before),
                            after_sha256=digest(payload), after_bytes=len(payload)))
        payloads[ordinal] = bytes(payload)
    result = copy.deepcopy(receipt)
    result.update(format=FORMAT, producer_sha256=producer_sha256,
        resource_profile_sha256=profile_sha256,
        scope='explicit edited TIM2; compressed provenance identifies original ancestor, not edited decode',
        edit_provenance=dict(format='at1-resource-edit-history-v1',
            baseline_blob_sha256=digest(blob), baseline_receipt_sha256=baseline_receipt_sha256,
            changes=sorted(changes, key=lambda row: row['ordinal'])))
    end = HEADER.size + len(payloads) * ROW.size
    for row, payload in zip(result['assets'], payloads):
        row.update(decoded_size=len(payload), payload_offset=end, sha256=digest(payload))
        end += len(payload)
        if end > rp.MAX_PACKAGE_BYTES:
            raise ValueError('edited package exceeds bound')
    result['blob_bytes'] = end
    output = header(result) + b''.join(row_bytes(row) for row in result['assets']) + b''.join(payloads)
    result['blob_sha256'] = digest(output)
    rp.package_binding(result, profile)
    return output, result, rp.manifest_header(result, profile).encode()


def bounded_read(path, limit):
    parent, name = parent_fd(path)
    try:
        with regular_at(parent, name) as source:
            data = source.read(limit + 1)
        if len(data) > limit:
            raise ValueError('edit input exceeds bound')
        return data
    finally:
        os.close(parent)


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result: raise ValueError('duplicate JSON key')
        result[key] = value
    return result


RECOVERED_FORMAT = 'at1-native-resource-recovered-baseline-v1'
# Independent code pin: changing a supplied profile cannot redefine the default.
RECOVERY_PROFILE_SHA256 = 'dc8bf53371af05eb225eafc3642f1e7a44a785b428180dc40f8afcb005fc90f0'


def default_indexed_package(blob, raw_profile):
    if digest(raw_profile) != RECOVERY_PROFILE_SHA256:
        raise ValueError('recovery requires the exact reviewed default profile')
    profile = json.loads(raw_profile, object_pairs_hook=unique_object)
    rp.validate_profile(profile)
    package = copy.deepcopy(profile['default_package'])
    if len(blob) != package['blob_bytes'] or digest(blob) != package['blob_sha256']:
        raise ValueError('recovery requires the exact reviewed default blob')
    from asset_registry import asset_id
    assets = []
    for i in range(package['asset_count']):
        row = ROW.unpack_from(blob, HEADER.size + i * ROW.size)
        original, logical = (field.split(b'\0',1)[0].decode('ascii') for field in row[:2])
        assets.append(dict(ordinal=row[2], source_ordinal=i,
            asset_id=asset_id(('RPK.BIN', package['root_name']), original),
            original=original, logical=logical, sector=row[3], compressed_size=row[4],
            decoded_size=row[5], payload_offset=row[6], compressed_sha256=row[8].hex(),
            sha256=row[9].hex(), gpu=dict(status='unresolved',keys=[])))
    package.update(assets=assets, scope='recovered indexed default package; no RPK read or decompression')
    validate_baseline(blob, package, profile)
    return package, profile


def recovered_record(package, profile):
    return dict(format=RECOVERED_FORMAT, package=package,
        evidence=dict(profile_sha256=RECOVERY_PROFILE_SHA256,
            elf_sha256=profile['elf_sha256'], blob_sha256=package['blob_sha256'],
            rpk_read=False, decompression_performed=False,
            compressed_hashes='inherited-from-pinned-default-blob'))


def recover_default(blob, elf, raw_profile):
    """Recover only the independently pinned shipped default; no source decode."""
    package, profile = default_indexed_package(blob, raw_profile)
    rp.validate_elf(elf, profile)
    # Actual ELF descriptor traversal, not receipt assertions about source rows.
    root_bound = package['root_sector'] * ar.SECTOR + package['root_size']
    root = ar.read_fp_index(elf, package['root_table_offset'], 1, root_bound)[0]
    if (root.name,root.sector,root.size) != (package['root_name'],package['root_sector'],package['root_size']):
        raise ValueError('recovered root differs from ELF descriptor')
    members = ar.read_fp_index(elf,package['inner_elf_offset'],package['asset_count'],package['root_size'])
    for ordinal,(member,row) in enumerate(zip(members,package['assets'])):
        if (member.name,member.sector,member.size,ordinal) != (row['original'],row['sector'],row['compressed_size'],row['source_ordinal']):
            raise ValueError('recovered row differs from ELF descriptor')
    return recovered_record(package, profile)


def recovered_baseline(receipt, blob, raw_profile):
    rp.fields(receipt, ('format','package','evidence'), label='recovered baseline')
    package, profile = default_indexed_package(blob, raw_profile)
    rp.package_binding(receipt['package'], profile)
    evidence = receipt['evidence']
    if (not isinstance(evidence,dict) or evidence.get('rpk_read') is not False
            or evidence.get('decompression_performed') is not False
            or receipt != recovered_record(package,profile)):
        raise ValueError('recovered baseline evidence/content mismatch')
    return package


def publish(destination, payloads, *, prefix='.at1-edit-'):
    parent, name = parent_fd(destination); fd = None
    try:
        try: os.stat(name, dir_fd=parent, follow_symlinks=False)
        except FileNotFoundError: pass
        else: raise FileExistsError('output already exists')
        stage = prefix + secrets.token_hex(16)
        os.mkdir(stage, 0o700, dir_fd=parent)
        fd = os.open(stage, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=parent)
        for member, data in payloads:
            write_new(fd, member, data)
        os.fsync(fd)
        owned = os.fstat(fd); current = os.stat(stage, dir_fd=parent, follow_symlinks=False)
        if (owned.st_dev, owned.st_ino) != (current.st_dev, current.st_ino):
            raise ValueError('edit staging identity changed')
        rename_new(parent, stage, name)
        current = os.stat(name, dir_fd=parent, follow_symlinks=False)
        if (owned.st_dev, owned.st_ino) != (current.st_dev, current.st_ino):
            raise ValueError('edit publication identity changed')
        os.fsync(parent)
    finally:
        if fd is not None: os.close(fd)
        os.close(parent)
        # Leave failed stages; never unlink paths another process could now own.


def recover_to_directory(blob_path, elf_path, profile_path, destination):
    blob = bounded_read(blob_path, rp.MAX_PACKAGE_BYTES)
    raw_profile = bounded_read(profile_path, 1 << 20)
    # Profile pin is checked before trusting its ELF length bound.
    _, profile = default_indexed_package(blob, raw_profile)
    elf = bounded_read(elf_path, profile['elf_size'])
    receipt = recover_default(blob, elf, raw_profile)
    publish(destination, [('recovered-baseline.json',json_bytes(receipt))], prefix='.at1-baseline-')
    return receipt


def directory_replacements(path, blob, receipt):
    """Capture known payloads through one owned directory capability.

    This is not an atomic multi-file snapshot. Extra files are never consulted;
    only fixed ordinal names and the unchanged baseline index are authoritative.
    """
    fd = directory_fd(path)
    try:
        start = HEADER.size + ROW.size * receipt['asset_count']
        with regular_at(fd, 'index.at1res') as source:
            index = source.read(start + 1)
        if index != blob[:start]:
            raise ValueError('editable directory index differs from baseline')
        pairs = []; total = start
        for ordinal, row in enumerate(receipt['assets']):
            with regular_at(fd, f'{ordinal:08d}.bin') as source:
                payload = source.read(rp.MAX_ASSET_BYTES + 1)
            envelope(payload)
            total += len(payload)
            if total > rp.MAX_PACKAGE_BYTES:
                raise ValueError('editable directory exceeds package bound')
            at = row['payload_offset']
            if payload != blob[at:at + row['decoded_size']]:
                pairs.append((ordinal, payload))
        if not pairs:
            raise ValueError('editable directory has no changed payloads')
        return pairs
    finally:
        os.close(fd)


def produce(blob_path, receipt_path, profile_path, replacements, destination, *, from_directory=None):
    if from_directory is not None and replacements:
        raise ValueError("choose explicit replacements or editable directory, not both")
    blob = bounded_read(blob_path, rp.MAX_PACKAGE_BYTES)
    raw_receipt = bounded_read(receipt_path, 64 << 20)
    raw_profile = bounded_read(profile_path, 1 << 20)
    receipt = json.loads(raw_receipt, object_pairs_hook=unique_object)
    profile = json.loads(raw_profile, object_pairs_hook=unique_object)
    if receipt.get('format') == RECOVERED_FORMAT:
        receipt = recovered_baseline(receipt, blob, raw_profile)
    if receipt.get('resource_profile_sha256') not in (None, digest(raw_profile)):
        raise ValueError('baseline/profile source digest mismatch')
    validate_baseline(blob, receipt, profile)
    if from_directory is not None:
        pairs = directory_replacements(from_directory, blob, receipt)
    else:
        pairs = []; seen = set(); total = HEADER.size + ROW.size * receipt['asset_count']
        for ordinal, path in replacements:
            if (type(ordinal) is not int or not 0 <= ordinal < receipt['asset_count']
                    or ordinal in seen):
                raise ValueError('duplicate/unknown replacement ordinal')
            seen.add(ordinal)
            payload = bounded_read(path, rp.MAX_ASSET_BYTES)
            total += len(payload)
            if total > rp.MAX_PACKAGE_BYTES:
                raise ValueError('edited package exceeds bound')
            pairs.append((ordinal, payload))
    output, evidence, manifest = rebind(blob, receipt, profile, pairs,
        baseline_receipt_sha256=digest(raw_receipt), profile_sha256=digest(raw_profile),
        producer_sha256=digest(Path(__file__).read_bytes()))
    publish(destination, [('fonts.at1res',output), ('native-resource-package.json',json_bytes(evidence)),
                          ('at1_resource_manifest.hpp',manifest)])
    return evidence


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('blob', 'profile', 'output'): p.add_argument('--'+name, type=Path, required=True)
    p.add_argument('--receipt',type=Path)
    p.add_argument('--recover-default-elf',type=Path,help='Recover default baseline receipt only; no RPK decode or build selection')
    selection = p.add_mutually_exclusive_group()
    selection.add_argument('--replace', action='append', metavar='ORDINAL=TIM2')
    selection.add_argument('--from-directory', type=Path, help='Read changed fixed ordinal payloads from a split package')
    a = p.parse_args(argv)
    if a.recover_default_elf:
        if a.receipt or a.replace or a.from_directory:
            p.error('default recovery cannot be combined with receipt or replacements')
        try: result = recover_to_directory(a.blob,a.recover_default_elf,a.profile,a.output)
        except (ValueError,OSError) as error: p.exit(1,str(error)+'\n')
        print(json.dumps(result,indent=2)); return 0
    if not a.receipt or not (a.replace or a.from_directory):
        p.error('edit requires --receipt and either --replace or --from-directory')
    try:
        replacements = []
        for item in a.replace or ():
            ordinal, path = item.split('=', 1)
            if not ordinal.isascii() or not ordinal.isdecimal(): raise ValueError('invalid ordinal')
            replacements.append((int(ordinal), Path(path)))
        result = produce(a.blob, a.receipt, a.profile, replacements, a.output, from_directory=a.from_directory)
    except (ValueError, OSError) as error: p.exit(1, str(error)+'\n')
    print(json.dumps(result, indent=2)); return 0

if __name__ == '__main__': raise SystemExit(main())
