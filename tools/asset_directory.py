#!/usr/bin/env python3
"""Import selected encoded assets into an editable PC directory.

No RPK/ISO reconstruction, codec conversion or gameplay backend is enabled.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import secrets
import sys
from types import MappingProxyType
from artonelico_resources import decompress_lzr
from asset_filesystem import directory_fd, parent_fd, regular_at, rename_new, write_new
from asset_byte_source import FileByteSource, MAX_READ_BYTES

FORMAT = 'at1-asset-directory-v1'
MAX_ASSET = 64 << 20
MAX_SOURCE = 16 << 30
MAX_ENTRIES = 4096
MAX_SNAPSHOT = 128 << 20
CHUNK = 1 << 20


def integer(value, low, high):
    if type(value) is not int or not low <= value <= high:
        raise ValueError('invalid integer/bounds')
    return value


def sha(value):
    if not isinstance(value, str) or len(value) != 64 or any(c not in '0123456789abcdef' for c in value):
        raise ValueError('invalid SHA-256')
    return value


def regular(path):
    parent,name=parent_fd(path)
    try: return regular_at(parent,name)
    finally: os.close(parent)


def bounded_at(root,relative,limit):
    with regular_at(root,relative) as stream:
        data=stream.read(limit+1)
    if len(data)>limit: raise ValueError('file exceeds size limit')
    return data


def bounded(path, limit):
    with regular(path) as stream:
        data = stream.read(limit + 1)
    if len(data) > limit:
        raise ValueError('file exceeds size limit')
    return data


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError('duplicate JSON key')
        result[key] = value
    return result


def load_json(path):
    return json.loads(bounded(path, 8 << 20), object_pairs_hook=unique_object)


def digest_stream(stream):
    stream.seek(0)
    h = hashlib.sha256()
    size = 0
    while data := stream.read(CHUNK):
        h.update(data)
        size += len(data)
        if size > MAX_SOURCE:
            raise ValueError('source too large')
    return size, h.hexdigest()


def digest_byte_source(source):
    """Importer policy over one owned descriptor; never load the whole RPK."""
    if source.size > MAX_SOURCE:
        raise ValueError('source too large')
    h = hashlib.sha256()
    for offset in range(0, source.size, min(CHUNK, MAX_READ_BYTES)):
        h.update(source.read_at(offset, min(CHUNK, MAX_READ_BYTES, source.size-offset)))
    return source.size, h.hexdigest()


def read_asset_extent(source, offset, size):
    """Materialize only the selected, already bounded encoded asset for LZR."""
    integer(size, 1, MAX_ASSET)
    return b''.join(source.read_at(at, min(MAX_READ_BYTES, offset+size-at))
                    for at in range(offset, offset+size, MAX_READ_BYTES))


def validate_rows(rows, source_size):
    if not isinstance(rows, list) or not 1 <= len(rows) <= MAX_ENTRIES:
        raise ValueError('invalid selection size')
    ids = set()
    files = set()
    for row in rows:
        if not isinstance(row, dict) or set(row) != {'asset_id', 'container_path', 'name', 'offset', 'size', 'original_sha256', 'file', 'codec', 'decoded_size', 'decoded_sha256'}:
            raise ValueError('invalid asset row schema')
        asset_id = row['asset_id']
        if not isinstance(asset_id, str) or not asset_id.startswith('at1:'):
            raise ValueError('invalid asset ID')
        token = sha(asset_id[4:])
        if asset_id in ids:
            raise ValueError('duplicate asset ID')
        ids.add(asset_id)
        ancestry = row['container_path']
        if not isinstance(ancestry, list) or not ancestry or ancestry[0] != 'RPK.BIN':
            raise ValueError('invalid archive ancestry')
        for name in [*ancestry, row['name']]:
            if not isinstance(name, str) or not name or any(ord(c)<32 or c in '\\:<>\"|?*' for c in name) or name.startswith('/') or any(p in ('', '.', '..') or p.endswith((' ','.')) or p.split('.')[0].upper() in {'CON','PRN','AUX','NUL',*(f'COM{i}' for i in '123456789¹²³'),*(f'LPT{i}' for i in '123456789¹²³')} for p in name.split('/')):
                raise ValueError('unsafe logical name')
        codec=row['codec']
        if codec not in {'identity','LZR'} or (codec=='LZR') != row['name'].endswith('.lzr'):
            raise ValueError('unsupported codec/name binding')
        integer(row['decoded_size'],1,MAX_ASSET);sha(row['decoded_sha256'])
        logical=row['name'][:-4] if codec=='LZR' else row['name']
        filename = '/'.join(['assets', *ancestry[1:], logical])
        if row['file'] != filename:
            raise ValueError('noncanonical asset filename')
        folded=filename.casefold()
        if any(folded==f or folded.startswith(f+'/') or f.startswith(folded+'/') for f in files):
            raise ValueError('ambiguous/case-colliding asset path')
        files.add(folded)
        canonical = json.dumps(['at1-resource-path-v1', ancestry, row['name']], ensure_ascii=True, separators=(',', ':')).encode('ascii')
        if hashlib.sha256(canonical).hexdigest() != token:
            raise ValueError('asset identity differs from ancestry/name')
        at = integer(row['offset'], 0, source_size)
        size = integer(row['size'], 1, MAX_ASSET)
        if size > source_size - at:
            raise ValueError('asset outside source')
        sha(row['original_sha256'])
    ordered = sorted(rows, key=lambda r: r['offset'])
    for left, right in zip(ordered, ordered[1:]):
        if left['offset'] + left['size'] > right['offset']:
            raise ValueError('overlapping selected assets/containers')
    return ordered


def source_row(original):
    """Canonical metadata projection only; caller retains admission and bounds.

    Preserves source coordinates and decoded identity, never reads bytes or
    authorizes replacement data. Each call returns a new dictionary; callers
    must not mutate the borrowed container_path list from source metadata.
    Codec/kind and source-binding admission remain at the existing call sites.
    """
    info=original['source'];decoded=original['decoded']
    name=original['archive_path'] or original['original_path']
    logical=name[:-4] if decoded['codec']=='LZR' else name
    return dict(asset_id=original['asset_id'],container_path=original['container_path'],
                name=original['archive_path'] or original['original_path'],offset=info['byte_offset'],
                size=info['size'],original_sha256=info['sha256'],codec=decoded['codec'],
                decoded_size=decoded['size'],decoded_sha256=decoded['sha256'],
                file='/'.join(['assets', *original['container_path'][1:], logical]))


def export(source, catalog_path, destination, asset_ids):
    catalog = load_json(catalog_path)
    if not isinstance(catalog, dict) or catalog.get('format') != 'at1-asset-registry-v1' or catalog.get('schema_version') != 1:
        raise ValueError('unsupported asset catalog')
    if not asset_ids or len(asset_ids) != len(set(asset_ids)):
        raise ValueError('explicit unique asset selection required')
    entries = catalog.get('assets')
    if not isinstance(entries, list):
        raise ValueError('invalid catalog assets')
    selected = [r for r in entries if isinstance(r, dict) and r.get('asset_id') in asset_ids]
    if len(selected) != len(asset_ids):
        raise ValueError('missing/ambiguous selected asset')
    rows = []
    for row in selected:
        if row.get('kind') == 'container' or row.get('decoded', {}).get('codec') not in {'identity','LZR'}:
            raise ValueError('only non-container identity/LZR assets supported')
        rows.append(source_row(row))
    destination = Path(destination)
    parent,name=parent_fd(destination)
    stage_fd=None
    try:
        try: os.stat(name,dir_fd=parent,follow_symlinks=False)
        except FileNotFoundError: pass
        else: raise FileExistsError('output directory already exists')
        with FileByteSource.open_path(source) as stream:
            source_size, source_hash = digest_byte_source(stream)
            if source_hash != sha(catalog['source_binding']['rpk_sha256']):
                raise ValueError('source/catalog digest mismatch')
            validate_rows(rows, source_size)
            manifest = dict(format=FORMAT, source_size=source_size, source_sha256=source_hash,
                            source_binding=catalog['source_binding'], assets=rows)
            stage='.at1-import-'+secrets.token_hex(16)
            os.mkdir(stage,0o700,dir_fd=parent)
            stage_fd=os.open(stage,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=parent)
            for row in rows:
                data=read_asset_extent(stream, row['offset'], row['size'])
                if len(data)!=row['size'] or hashlib.sha256(data).hexdigest()!=row['original_sha256']:
                    raise ValueError('asset differs from catalog')
                if row['codec']=='LZR': data=decompress_lzr(data,maximum_size=MAX_ASSET)
                if len(data)!=row['decoded_size'] or hashlib.sha256(data).hexdigest()!=row['decoded_sha256']:
                    raise ValueError('decoded asset differs from catalog')
                write_new(stage_fd,row['file'],data)
            marker='.workspace-'+secrets.token_hex(16)+'.tmp'
            write_new(stage_fd,marker,(json.dumps(manifest,indent=2)+'\n').encode())
            rename_new(stage_fd,marker,'workspace.json')
            os.fsync(stage_fd)
            # Detect a removed/replaced stage before publication. No path-based
            # cleanup follows: an unsuccessful hidden stage is left for review.
            actual=os.stat(stage,dir_fd=parent,follow_symlinks=False)
            owned=os.fstat(stage_fd)
            if (actual.st_dev,actual.st_ino)!=(owned.st_dev,owned.st_ino):
                raise ValueError('staging directory identity changed')
            rename_new(parent,stage,name)
            published=os.stat(name,dir_fd=parent,follow_symlinks=False)
            if (published.st_dev,published.st_ino)!=(owned.st_dev,owned.st_ino):
                raise ValueError('published directory identity changed')
            os.fsync(parent)
        return manifest
    finally:
        if stage_fd is not None: os.close(stage_fd)
        os.close(parent)
        # Deliberately do not unlink paths on failure: another process may have
        # replaced a directory entry. No foreign/partially edited data is deleted.


def validated_selection(manifest, source_catalog):
    """Lazily validate source identities; yield immutable (asset_id, filename).

    No IO or payload ownership. Iteration order is intentional: callers retain
    the original validation/read/error interleaving. Inputs must not be mutated
    concurrently during iteration. Success establishes source binding, not the
    validity or immutability of any edited replacement bytes.
    """
    if not isinstance(manifest, dict) or set(manifest) != {'format','source_size','source_sha256','source_binding','assets'} or manifest['format'] != FORMAT:
        raise ValueError('invalid directory manifest')
    size = integer(manifest['source_size'],1,MAX_SOURCE)
    validate_rows(manifest['assets'],size)
    if (not isinstance(source_catalog,dict) or source_catalog.get('format')!='at1-asset-registry-v1'
            or source_catalog.get('schema_version')!=1
            or manifest['source_binding']!=source_catalog.get('source_binding')
            or manifest['source_sha256']!=source_catalog['source_binding'].get('rpk_sha256')):
        raise ValueError('directory/source catalog binding mismatch')
    known={}
    for row in source_catalog.get('assets',[]):
        key=row['asset_id']
        if key in known: raise ValueError('ambiguous source catalog')
        known[key]=row
    for row in manifest['assets']:
        original=known.get(row['asset_id'])
        if not original or original.get('kind')=='container' or original.get('decoded',{}).get('codec') not in {'identity','LZR'}:
            raise ValueError('unknown/unsupported source asset')
        expected=source_row(original)
        if row!=expected: raise ValueError('directory asset differs from source catalog')
        yield row['asset_id'], row['file']


class DirectorySnapshot:
    """Immutable tooling provider, not a self-authorizing gameplay mod loader.

    Caller supplies a trusted source catalog, not one chosen by this directory.
    Only identity/LZR, non-container assets may appear. Missing selected files
    produce a miss so an owning resolver can retain original data. Edited bytes
    need not have the original length/hash; their format semantics are not proved.
    """
    def __init__(self, workspace, source_catalog):
        root=directory_fd(workspace)
        try: self._load(root,source_catalog)
        finally: os.close(root)

    def _load(self,root,source_catalog):
        manifest=json.loads(bounded_at(root,'workspace.json',8<<20),object_pairs_hook=unique_object)
        payloads={};digests={};total=0;selected=[]
        for asset_id, filename in validated_selection(manifest,source_catalog):
            selected.append((asset_id,filename))
            # A symlink is an error, including broken ones; never turn it into a
            # silent miss. Regular absent files intentionally retain originals.
            try: data=bounded_at(root,filename,MAX_ASSET)
            except FileNotFoundError: continue
            if not data: raise ValueError('empty replacement refused')
            total+=len(data)
            if total>MAX_SNAPSHOT: raise ValueError('directory snapshot budget exceeded')
            payloads[asset_id]=data;digests[asset_id]=hashlib.sha256(data).hexdigest()
        self._payloads=MappingProxyType(payloads)
        self.digests=MappingProxyType(digests)
        # Selected rows already passed the same catalog validation above. Build
        # the report from this capture, never by reopening a workspace pathname.
        selected_ids={asset_id for asset_id,_ in selected}
        originals={r['asset_id']:(r['decoded']['size'],r['decoded']['sha256'])
                   for r in source_catalog['assets'] if r['asset_id'] in selected_ids}
        self.entries=tuple(MappingProxyType(dict(asset_id=asset_id,file=filename,
            present=asset_id in payloads,original_bytes=originals[asset_id][0],
            original_sha256=originals[asset_id][1],
            captured_bytes=len(payloads[asset_id]) if asset_id in payloads else None,
            captured_sha256=digests.get(asset_id),
            digest_changed=(digests[asset_id]!=originals[asset_id][1]) if asset_id in payloads else None))
            for asset_id,filename in selected)

    def get(self, asset_id):
        """Known captured override bytes or None; performs no filesystem IO."""
        return self._payloads.get(asset_id)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source',type=Path,required=True,help='read-only extracted RPK reference')
    parser.add_argument('--catalog',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--asset-id',action='append',required=True)
    args=parser.parse_args()
    try: result=export(args.source,args.catalog,args.output,args.asset_id)
    except (ValueError,OSError,KeyError,TypeError) as error: parser.exit(1,str(error)+'\n')
    print(json.dumps(result,indent=2))

if __name__=='__main__': main()
