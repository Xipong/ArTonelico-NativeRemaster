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
import resource_profile as rp
from resource_profile import HEADER, ROW, header, row_bytes
import artonelico_resources as ar
from at1_tim2 import inspect_tim2
from asset_filesystem import parent_fd, regular_at, write_new, rename_new, sync_directory

FORMAT = 'at1-native-resources-edited-v1'


def digest(data):
    return hashlib.sha256(data).hexdigest()


def json_bytes(value):
    return (json.dumps(value, indent=2) + '\n').encode()


def envelope(payload):
    if not 16 <= len(payload) <= rp.MAX_ASSET_BYTES:
        raise ValueError('replacement TIM2 size bound')
    if inspect_tim2(payload)['pixel_decode'] == 'unsupported':
        raise ValueError('unsupported replacement TIM2 envelope')


def validate_baseline(blob, receipt, profile):
    rp.validate_profile(profile)
    rp.package_binding(receipt, profile)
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
           profile_sha256, producer_sha256, load=None):
    """Validate the immutable baseline before loading any replacement payload."""
    payloads = validate_baseline(blob, receipt, profile)
    for value in (baseline_receipt_sha256, profile_sha256, producer_sha256):
        rp.hash256(value, 'edit input digest')
    result = copy.deepcopy(receipt)
    seen, changes = set(), []
    replacement_bytes = HEADER.size + ROW.size * len(payloads)
    for ordinal, source in replacements:
        if type(ordinal) is not int or not 0 <= ordinal < len(payloads) or ordinal in seen:
            raise ValueError('duplicate/unknown replacement ordinal')
        seen.add(ordinal)
        payload = source if load is None else load(source)
        envelope(payload)
        replacement_bytes += len(payload)
        if replacement_bytes > rp.MAX_PACKAGE_BYTES:
            raise ValueError('edited package exceeds bound')
        if payloads[ordinal] == payload:
            raise ValueError('replacement does not change payload')
        row = result['assets'][ordinal]
        after = digest(payload)
        changes.append(dict(ordinal=ordinal, before_sha256=row['sha256'], before_bytes=row['decoded_size'],
                            after_sha256=after, after_bytes=len(payload)))
        row.update(decoded_size=len(payload), sha256=after)
        payloads[ordinal] = bytes(payload)
    if not changes:
        raise ValueError('explicit replacement count')
    result.update(format=FORMAT, producer_sha256=producer_sha256,
        resource_profile_sha256=profile_sha256,
        scope='explicit edited TIM2; compressed provenance identifies original ancestor, not edited decode',
        edit_provenance=dict(format='at1-resource-edit-history-v1',
            baseline_blob_sha256=receipt['blob_sha256'], baseline_receipt_sha256=baseline_receipt_sha256,
            changes=sorted(changes, key=lambda row: row['ordinal'])))
    end = HEADER.size + len(payloads) * ROW.size
    for row in result['assets']:
        row['payload_offset'] = end
        end += row['decoded_size']
        if end > rp.MAX_PACKAGE_BYTES:
            raise ValueError('edited package exceeds bound')
    result['blob_bytes'] = end
    output = header(result) + b''.join(row_bytes(row) for row in result['assets']) + b''.join(payloads)
    result['blob_sha256'] = digest(output)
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


# A supplied profile cannot redefine the shipped package.
DEFAULT_PROFILE_SHA256 = '071dec4eeddac6fd0d185fe53a0567e999791a1c0141d9799d04027f0d2673aa'


def publish(destination, payloads):
    parent, name = parent_fd(destination); fd = None
    try:
        try: os.stat(name, dir_fd=parent, follow_symlinks=False)
        except FileNotFoundError: pass
        else: raise FileExistsError('output already exists')
        stage = '.at1-edit-' + secrets.token_hex(16)
        os.mkdir(stage, 0o700, dir_fd=parent)
        fd = os.open(stage, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=parent)
        for member, data in payloads:
            write_new(fd, member, data)
        sync_directory(fd, recursive=True)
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


def checked_default(profile, raw_profile, elf_path):
    if digest(raw_profile) != DEFAULT_PROFILE_SHA256:
        raise ValueError('default edit requires the reviewed profile')
    package = profile['default_package']
    elf = bounded_read(elf_path, profile['elf_size'])
    image = rp.validate_elf(elf, profile)
    # Actual ELF descriptor traversal, not receipt assertions about source rows.
    root_bound = package['root_sector'] * ar.SECTOR + package['root_size']
    root = ar.read_fp_index(image, package['root_table_offset'], 1, root_bound)[0]
    if (root.name,root.sector,root.size) != (package['root_name'],package['root_sector'],package['root_size']):
        raise ValueError('default root differs from ELF descriptor')
    members = ar.read_fp_index(image,package['inner_elf_offset'],package['asset_count'],package['root_size'])
    for ordinal,(member,row) in enumerate(zip(members,package['assets'])):
        if (member.name,member.sector,member.size,ordinal) != (row['original'],row['sector'],row['compressed_size'],row['source_ordinal']):
            raise ValueError('default row differs from ELF descriptor')
    return package


def produce(blob_path, receipt_path, profile_path, replacements, destination, *, default_elf=None):
    if (receipt_path is None) == (default_elf is None):
        raise ValueError('choose one resource baseline')
    blob = bounded_read(blob_path, rp.MAX_PACKAGE_BYTES)
    raw_profile = bounded_read(profile_path, 1 << 20)
    profile = json.loads(raw_profile, object_pairs_hook=unique_object)
    if default_elf is not None:
        receipt = checked_default(profile, raw_profile, default_elf)
        raw_receipt = json_bytes(receipt)
    else:
        raw_receipt = bounded_read(receipt_path, 64 << 20)
        receipt = json.loads(raw_receipt, object_pairs_hook=unique_object)
    if receipt.get('resource_profile_sha256') not in (None, digest(raw_profile)):
        raise ValueError('baseline/profile source digest mismatch')
    output, evidence, manifest = rebind(blob, receipt, profile, replacements,
        baseline_receipt_sha256=digest(raw_receipt), profile_sha256=digest(raw_profile),
        producer_sha256=digest(Path(__file__).read_bytes()), load=lambda path: bounded_read(path, rp.MAX_ASSET_BYTES))
    publish(destination, [('fonts.at1res',output), ('native-resource-package.json',json_bytes(evidence)),
                          ('at1_resource_manifest.hpp',manifest)])
    return evidence


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('blob', 'profile', 'output'): p.add_argument('--'+name, type=Path, required=True)
    source = p.add_mutually_exclusive_group(required=True)
    source.add_argument('--receipt', type=Path)
    source.add_argument('--default-elf', type=Path, help='Use the indexed default package from the reviewed profile')
    p.add_argument('--replace', required=True, action='append', metavar='ORDINAL=TIM2')
    a = p.parse_args(argv)
    try:
        replacements = []
        for item in a.replace:
            ordinal, path = item.split('=', 1)
            if not ordinal.isascii() or not ordinal.isdecimal(): raise ValueError('invalid ordinal')
            replacements.append((int(ordinal), Path(path)))
        result = produce(a.blob, a.receipt, a.profile, replacements, a.output, default_elf=a.default_elf)
    except (ValueError, OSError) as error: p.exit(1, str(error)+'\n')
    print(json.dumps(result, indent=2)); return 0

if __name__ == '__main__': raise SystemExit(main())
