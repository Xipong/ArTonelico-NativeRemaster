"""Encode synthetic LZR control words without using the production decoder."""
import struct


def encoded(modes, payload, size):
    flags = bytearray((len(modes) + 3) // 4)
    for index, mode in enumerate(modes):
        flags[index // 4] |= mode << (6 - (index % 4) * 2)
    return b'LZR\0' + struct.pack('<III', len(modes) * 2, len(payload), size) + flags + payload
