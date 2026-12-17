"""Build only AT1SAVB2 from matching retail backgrounds and reviewed RGB edits.

The two folders hold SAVE_BG1..3, as 640x448 straight RGBA .png or raw
row-major .rgba. Never relabel an old pack: edited RGB values are absolute.
"""
import argparse
from pathlib import Path
import struct
import zlib

WIDTH, HEIGHT = 640, 448
X0, Y0, X1, Y1 = 57, 350, 254, 384
# Native IDEC (reset matrix) macroblock RGB and the row-major RGB region.
SOURCES = (
    (0x4b88b7c721427051, 0x784daee9c7597f42),
    (0x4b469a7c44bff51c, 0x60479c9bbbbd8959),
    (0xcec80489ee16994e, 0x9ecbf63669da26b2),
)


def fnv(chunks):
    value = 0xcbf29ce484222325
    for chunk in chunks:
        for octet in chunk:
            value = ((value ^ octet) * 0x100000001b3) & 0xffffffffffffffff
    return value


def pixels(folder, stem):
    files = [p for p in (folder / (stem + s) for s in ('.rgba', '.png')) if p.is_file()]
    if len(files) != 1:
        raise ValueError(f'{folder}: need exactly one {stem}.rgba or {stem}.png')
    path = files[0]
    if path.suffix == '.png':
        from PIL import Image
        with Image.open(path) as im:
            if im.format != 'PNG' or im.mode != 'RGBA' or im.size != (WIDTH, HEIGHT) or im.n_frames != 1:
                raise ValueError(f'{path}: expected a single 640x448 RGBA PNG')
            return im.tobytes()
    with path.open('rb') as f:
        data = f.read(WIDTH * HEIGHT * 4 + 1)
    if len(data) != WIDTH * HEIGHT * 4:
        raise ValueError(f'{path}: wrong RGBA byte count')
    return data


def signature(data):
    def rgb(x, y):
        start = 4 * (y * WIDTH + x)
        return data[start:start + 3]
    frame = fnv(rgb(x, y) for top in range(0, HEIGHT, 16) for left in range(0, WIDTH, 16)
                for y in range(top, top + 16) for x in range(left, left + 16))
    crop = fnv(rgb(x, y) for y in range(Y0, Y1) for x in range(X0, X1))
    return frame, crop


def phase(index, original, edited):
    frame, crop = signature(original)
    if (frame, crop) != SOURCES[index]:
        raise ValueError(f'SAVE_BG{index+1}: wrong retail source')
    if original[3::4] != edited[3::4]:
        raise ValueError('alpha must remain unchanged')
    records = bytearray()
    for i in range(0, len(original), 4):
        if original[i:i + 3] == edited[i:i + 3]:
            continue
        y, x = divmod(i // 4, WIDTH)
        if not (X0 <= x < X1 and Y0 <= y < Y1):
            raise ValueError(f'edit outside the caption at ({x}, {y})')
        xy = (y - Y0) * (X1 - X0) + x - X0
        records.extend(struct.pack('<H3s', xy, edited[i:i + 3]))
    if not records:
        raise ValueError(f'SAVE_BG{index+1}: no caption edits')
    return struct.pack('<IIIQQ', index + 6, len(records) // 5, len(records), crop, frame) + records


def build(before, after):
    result = bytearray(struct.pack('<8s6H', b'AT1SAVB2', WIDTH, HEIGHT, X0, Y0, X1, Y1))
    for i in range(3):
        name = f'SAVE_BG{i+1}'
        result.extend(phase(i, pixels(before, name), pixels(after, name)))
    return result + struct.pack('<I', zlib.crc32(result))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('before', 'after', 'output'):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    try:
        data = build(args.before, args.after)
        with args.output.open('xb') as out:
            out.write(data)
    except (OSError, ValueError) as error:
        parser.error(str(error))
