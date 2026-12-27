"""Independent little-endian PS2 executable with one loadable resource table."""
import struct


def fake_elf(entries, table=0x100, base=0x100000):
    data = bytearray(0x1000)
    data[:7] = b"\x7fELF\x01\x01\x01"
    struct.pack_into("<HHI", data, 16, 2, 8, 1)
    struct.pack_into("<H", data, 40, 52)
    struct.pack_into("<I", data, 28, 52)
    struct.pack_into("<HH", data, 42, 32, 1)
    struct.pack_into("<8I", data, 52, 1, 0, base, base, len(data), len(data), 7, 4096)
    cursor = 0x600
    for i, entry in enumerate(entries):
        name = entry.name.encode("ascii") + b"\0"
        data[cursor:cursor+len(name)] = name
        struct.pack_into("<3I", data, table+i*12, base+cursor, entry.sector, entry.size)
        cursor += len(name)
    return bytes(data)
