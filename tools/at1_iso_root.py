"""Bounded ISO9660 root-directory view over an existing positional reader."""
import os
import struct

SECTOR = 2048
ISO_BYTES = 3783163904
ISO_SHA256 = 'e35baa27f64b60f05e9abb532b89fce19aedc1a3466c0d5329c77359bcc8cb0e'
SOURCE_INDEX_SHA256 = '392eca23b035d0d59a230e77fe0a9cbfba685313293e8ba7ca0edc80f522bcba'
ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
BOOT_PROGRAM = 'cdrom0:\\SLPS_256.04;1'


def read_exact(stream, count):
    data = stream.read(count)
    if len(data) != count:
        raise ValueError('truncated ISO read')
    return data


class IsoReader:
    def __init__(self, path):
        self.file = path.open('rb')
        self.logical_bytes = os.fstat(self.file.fileno()).st_size

    def read(self, offset, count):
        if not 0 <= offset <= self.logical_bytes or not 0 <= count <= self.logical_bytes - offset:
            raise ValueError('read outside ISO')
        self.file.seek(offset)
        return read_exact(self.file, count)

    def close(self):
        self.file.close()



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

