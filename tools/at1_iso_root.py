"""Bounded ISO9660 root-directory view over an existing positional reader."""
import os
from native_sources import engine_tool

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
    volume = engine_tool('tkte_media').IsoVolume(reader.read, logical_bytes=reader.logical_bytes)
    return volume.root_files()

