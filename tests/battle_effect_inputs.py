"""Extract only the two pinned retail Hymnos materials, locally."""
from hashlib import sha256
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))

from artonelico_resources import read_elf_index, decompress_lzr
from asset_registry import fp_tables
from compare_battle_typography import decode_linear_indexed
from install_rpk_assets import ARCHIVE_BYTES
import program_image
from resource_profile import load_profile, validate_elf


def extract_battle_materials(data, output):
    elf = program_image.read_directory(Path(data))
    profile = load_profile()
    image = validate_elf(elf, profile)
    roots = read_elf_index(elf, ARCHIVE_BYTES)
    ordinal, _, _, _, members = next(row for row in fp_tables(elf, roots, profile)
                                      if row[1].name == 'fpack/effect.fp')
    if ordinal != 2490:
        raise ValueError('Unexpected effect archive ordinal')
    rows, pixels = [], []
    with (Path(data) / 'assets/rpk/fpack/effect.fp').open('rb') as pack:
        for i, member_index, expected in (
            (1, 15, '528f7fd317dcef0003efb92c82be4f3a5164fcc1d6d5357437c2b34702b4b5bc'),
            (2, 17, '56572a29b6119f5e293f259b9a07ce52937b103b945dc8c9fd189bf83accad56'),
        ):
            name = f'res/TIM/effect/eff_{i}.tm2'
            ordinal, _, pointer = struct.unpack_from('<3I', elf, image.offset(0x4373a0+12*(i-1), 12))
            member = members[member_index]
            if ordinal != 230+i or image.cstring(pointer, 64) != name.encode()+b'\0' or member.name != name+'.lzr':
                raise ValueError(f'Cannot bind retail texture {name}')
            pack.seek(member.offset)
            tim = decompress_lzr(pack.read(member.size), maximum_size=1 << 20)
            if sha256(tim).hexdigest() != expected:
                raise ValueError(f'Retail texture hash mismatch: {name}')
            rgba, w, h = decode_linear_indexed(tim, max_palette_alpha=255)
            if (w, h) != (128, 128):
                raise ValueError(f'Unexpected dimensions: {name}')
            pixels.append(rgba)  # eff_1 has authored alpha above 0x80
            rows.append(dict(name=name, tim2_sha256=expected))
    output.write_bytes(b''.join(pixels))
    return dict(kind='retail-tim2', sources=rows, rgba_sha256=sha256(output.read_bytes()).hexdigest())
