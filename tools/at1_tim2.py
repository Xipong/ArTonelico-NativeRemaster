"""Byte-only TIM2 envelope inspection. No files, catalog, decoder or renderer state."""
import struct


def inspect_tim2(data: bytes, *, error_type=ValueError):
    """Inspect the confirmed TIM2 envelope; leave unsupported pixel layouts opaque.

    This inventories pictures/CLUT/mip metadata. It does not convert pixels, make
    an RGBA image, guess UVs or claim that a GPU key has been established.
    """
    if len(data) < 16 or data[:4] != b'TIM2':
        raise error_type('invalid TIM2 header')
    if data[4] not in (3, 4) or data[5] not in (0, 1):
        return {'format': 'TIM2', 'pixel_decode': 'unsupported', 'reason': 'version/alignment'}
    count = struct.unpack_from('<H', data, 6)[0]
    if count < 1 or count > (len(data) - 16) // 48:
        raise error_type('invalid TIM2 picture count')
    alignment = 16 if data[5] == 0 else 128
    cursor = (16 + alignment - 1) // alignment * alignment
    pictures = []
    for ordinal in range(count):
        if cursor + 48 > len(data):
            raise error_type('truncated TIM2 picture header')
        total, clut_bytes, image_bytes, header_bytes, colors = struct.unpack_from('<IIIHH', data, cursor)
        picture_format, mipmaps, clut_type, image_type = struct.unpack_from('<4B', data, cursor + 16)
        width, height = struct.unpack_from('<HH', data, cursor + 20)
        tex0, tex1 = struct.unpack_from('<QQ', data, cursor + 24)
        if (header_bytes < 48 or total < header_bytes or total != header_bytes + image_bytes + clut_bytes or
                total > len(data) - cursor or width == 0 or height == 0 or image_bytes == 0):
            raise error_type('invalid TIM2 picture bounds')
        pictures.append(dict(ordinal=ordinal, offset=cursor, size=total, width=width,
                             height=height, mipmaps=mipmaps, image_type=image_type,
                             clut_type=clut_type, clut_colors=colors, picture_format=picture_format,
                             image_bytes=image_bytes, clut_bytes=clut_bytes,
                             tex0=f'{tex0:016x}', tex1=f'{tex1:016x}'))
        cursor += total
        if ordinal + 1 < count:
            cursor = (cursor + alignment - 1) // alignment * alignment
    return {'format': 'TIM2', 'pictures': pictures, 'pixel_decode': 'not_requested'}
