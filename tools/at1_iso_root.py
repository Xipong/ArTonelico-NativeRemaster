"""Bounded ISO9660 root-directory view over an existing positional reader."""
import struct

SECTOR = 2048


def root_files(reader):
    pvd = reader.read(16 * SECTOR, SECTOR)
    if pvd[:7] != b'\x01CD001\x01':
        raise ValueError('missing ISO9660 PVD')
    lba, size = struct.unpack_from('<I', pvd, 158)[0], struct.unpack_from('<I', pvd, 166)[0]
    if not 34 <= size <= 16 << 20:
        raise ValueError('invalid root directory size')
    directory = reader.read(lba * SECTOR, size)
    files, at = {}, 0
    while at < size:
        n = directory[at]
        if not n:
            at = (at // SECTOR + 1) * SECTOR
            continue
        if n < 34 or at + n > size:
            raise ValueError('invalid directory record')
        row = directory[at:at+n]
        namesize = row[32]
        if 33 + namesize > n or row[25] & 0x80:
            raise ValueError('unsupported directory name/multi-extent')
        name = row[33:33+namesize].split(b';')[0]
        if name not in {b'\0', b'\1'}:
            name = name.decode('ascii').upper()
            if name in files:
                raise ValueError('duplicate member')
            sector, length = struct.unpack_from('<I', row, 2)[0], struct.unpack_from('<I', row, 10)[0]
            if sector * SECTOR > reader.logical_bytes or length > reader.logical_bytes-sector*SECTOR:
                raise ValueError('member outside disc')
            files[name] = (sector * SECTOR, length, bool(row[25] & 2))
        at += n
    return files

