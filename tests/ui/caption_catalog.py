"""Small synthetic caption catalog shared by Windows and portable fixtures."""
import struct
import zlib


def minimal_catalog(path, profile, digest, *, menu=True):
    from build_native_labels import FONT_FILE, HEADER, MAGIC
    font = FONT_FILE.read_bytes()
    row = profile['labels'][0]
    entries = [(0, int(row['sprite'], 16), 16, 0, *row['size'], 'Тест')]
    if menu:
        entries.extend([
            (1, 0x411ce0, 24, 0, 154, 32, 'Система'),
            (0, 0x4157d0, 12, 1, 163, 16, 'НЕТ ДАННЫХ'),
            (0, 0x412db4, 13, 1, 38, 21, 'Сырьё'),
        ])
    out = bytearray(HEADER.pack(MAGIC, bytes.fromhex(profile['elf_sha256']), bytes.fromhex(digest),
                                len(entries), len(font)) + font)
    for page, sprite, size, inset, width, height, text in entries:
        data = text.encode()
        out += struct.pack('<III6iI', 1, page, sprite, size, size, inset, 0, width, height, len(data)) + data
    out += struct.pack('<I', zlib.crc32(out))
    path.write_bytes(out)
