"""Small synthetic caption catalog shared by Windows and portable fixtures."""
import struct
import zlib


def minimal_catalog(path, profile, digest):
    from build_native_labels import FONT_FILE, HEADER, MAGIC
    font = FONT_FILE.read_bytes()
    out = bytearray(HEADER.pack(MAGIC, bytes.fromhex(profile['elf_sha256']), bytes.fromhex(digest),
                                4, len(font)) + font)
    row=profile['labels'][0];width,height=row['size']
    text='Тест'.encode()
    out+=struct.pack('<III6iI',1,0,int(row['sprite'],16),16,16,0,0,width,height,len(text))+text
    title='Система'.encode()
    out+=struct.pack('<III6iI',1,1,0x411ce0,24,24,0,0,154,32,len(title))+title
    empty_slot='НЕТ ДАННЫХ'.encode()
    out+=struct.pack('<III6iI',1,0,0x4157d0,12,12,1,0,163,16,len(empty_slot))+empty_slot
    material_tab='Сырьё'.encode()
    out+=struct.pack('<III6iI',1,0,0x412db4,13,13,1,0,38,21,len(material_tab))+material_tab
    out+=struct.pack('<I',zlib.crc32(out))
    path.write_bytes(out)
