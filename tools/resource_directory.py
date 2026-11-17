#!/usr/bin/env python3
"""Split a reviewed AT1RES blob into the runtime's native directory layout.

This preserves bytes, not an authorization to edit them. Runtime still requires
its compiled PackageBinding. Linux/WSL atomic publisher; no gameplay execution.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import secrets
import struct
# Preserve standalone/spec imports without mutating sys.path or sys.modules.
import importlib.util
_spec = importlib.util.spec_from_file_location('_resource_directory_filesystem', Path(__file__).with_name('asset_filesystem.py'))
_fs = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_fs)
parent_fd, regular_at, write_new, rename_new = _fs.parent_fd, _fs.regular_at, _fs.write_new, _fs.rename_new

MAX_BYTES=128 << 20
MAX_ASSET=16 << 20
MAX_COUNT=65536


def split_bytes(data, expected_sha256):
    if (not isinstance(expected_sha256,str) or len(expected_sha256)!=64
            or any(c not in '0123456789abcdef' for c in expected_sha256)
            or not 128<=len(data)<=MAX_BYTES
            or hashlib.sha256(data).hexdigest()!=expected_sha256):
        raise ValueError('AT1RES reviewed size/digest mismatch')
    magic,version,count,row_bytes,header_bytes,start,total=struct.unpack_from('<8s6I',data)
    if (magic!=b'AT1RES01' or version!=1 or row_bytes!=224 or header_bytes!=128
            or not 1<=count<=MAX_COUNT or start!=128+224*count or start>len(data) or total!=len(data)):
        raise ValueError('AT1RES directory index geometry')
    rows=[('index.at1res',data[:start])]
    end=start
    for i in range(count):
        row=128+224*i
        ordinal=struct.unpack_from('<I',data,row+128)[0]
        size,offset=struct.unpack_from('<II',data,row+140)
        if ordinal!=i or offset!=end or not 16<=size<=MAX_ASSET or size>len(data)-offset:
            raise ValueError('AT1RES directory extent bounds')
        payload=data[offset:offset+size]
        if hashlib.sha256(payload).digest()!=data[row+184:row+216]:
            raise ValueError('AT1RES payload digest mismatch')
        rows.append((f'{i:08d}.bin',payload));end+=size
    if end!=len(data):raise ValueError('AT1RES directory trailing bytes')
    return rows


def export(source,destination,expected_sha256):
    parent,name=parent_fd(source)
    try:
        with regular_at(parent,name) as stream:data=stream.read(MAX_BYTES+1)
    finally:os.close(parent)
    rows=split_bytes(data,expected_sha256)
    parent,name=parent_fd(destination);stage_fd=None
    try:
        try:os.stat(name,dir_fd=parent,follow_symlinks=False)
        except FileNotFoundError:pass
        else:raise FileExistsError('output directory already exists')
        stage='.at1-resource-'+secrets.token_hex(16)
        os.mkdir(stage,0o700,dir_fd=parent)
        stage_fd=os.open(stage,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=parent)
        for member,payload in rows:write_new(stage_fd,member,payload)
        os.fsync(stage_fd)
        actual=os.stat(stage,dir_fd=parent,follow_symlinks=False);owned=os.fstat(stage_fd)
        if (actual.st_dev,actual.st_ino)!=(owned.st_dev,owned.st_ino):
            raise ValueError('resource directory staging identity changed')
        rename_new(parent,stage,name)
        published=os.stat(name,dir_fd=parent,follow_symlinks=False)
        if (published.st_dev,published.st_ino)!=(owned.st_dev,owned.st_ino):
            raise ValueError('resource directory publication identity changed')
        os.fsync(parent)
    finally:
        if stage_fd is not None:os.close(stage_fd)
        os.close(parent)
        # No path cleanup on failure: a concurrent process may own that entry.
    return {'format':'at1-resource-directory-v1','blob_sha256':expected_sha256,
            'blob_bytes':len(data),'asset_count':len(rows)-1,
            'runtime_admission':'compiled PackageBinding still required'}


def main(argv=None):
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--source',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    p.add_argument('--expected-sha256',required=True)
    a=p.parse_args(argv)
    try:result=export(a.source,a.output,a.expected_sha256)
    except (ValueError,OSError) as error:p.exit(1,str(error)+'\n')
    print(json.dumps(result,indent=2));return 0

if __name__=='__main__':raise SystemExit(main())
