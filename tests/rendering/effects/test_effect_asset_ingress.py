"""Retail FP source -> authored AOT TIM loader -> native HSE atlas leases (CPU)."""
from hashlib import sha256
import os
from pathlib import Path
import re
import shlex
import struct
import subprocess
import sys

import pytest
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from install_rpk_assets import ARCHIVE_BYTES
import program_image
from native_compilation_fixture import assert_raw_mutations_rejected, planned_sources
from retail_test_inputs import private_path
from rendering.effects.test_effect_hse_source import ASSETS, ROOT, ar, fp_tables, load_profile
from test_native_battle_pointer import wrap

from aot_stage import source_block_with_newline as body
from native_effect_plan import authenticate_elf

INGRESS_UNITS = ('unit_0002.cpp', 'unit_0003.cpp', 'unit_0027.cpp')


def test_retail_tim_loader_ingress(tmp_path):
    data = private_path('game-data/retail-2f0a3fe2-components', 'AT1_EFFECT_DATA')
    aot = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_GENERATED')
    if data is None or aot is None:
        pytest.skip('requires AT1_EFFECT_DATA and AT1_GENERATED, or AT1_PRIVATE_ROOT')
    pack_path = data / 'assets/rpk/fpack/M21B.fp'
    if not all(path.is_file() for path in (pack_path, *(aot/name for name in INGRESS_UNITS))):
        pytest.skip('exact retail RPK and original generated AOT unavailable')
    elf = program_image.read_directory(data)
    image = authenticate_elf(elf)
    roots = ar.read_elf_index(elf,ARCHIVE_BYTES)
    (_, root, _, _, members), = [row for row in fp_tables(elf,roots,load_profile()) if row[1].name=='fpack/M21B.fp']
    inputs = []
    with pack_path.open('rb') as source:
        for id_, name in ((3805,'m21b_09.tim'), (3808,'m21b_12.tim')):
            ordinal, expected = ASSETS[name]
            asset = members[ordinal]
            assert asset.name == f'anm/M21B/{name}.lzr'
            image_id, _, ptr = struct.unpack_from('<III', image.read(0x561698+id_*12,12))
            assert image_id == id_ and image.cstring(ptr,64) == f'anm/M21B/{name}\0'.encode('ascii')
            source.seek(asset.offset)
            tim = ar.decompress_lzr(source.read(asset.size), maximum_size=66080)
            assert sha256(tim).hexdigest() == expected
            inputs.append(tmp_path/name)
            inputs[-1].write_bytes(tim)

    original = {name:(aot/name).read_text() for name in INGRESS_UNITS}
    source_elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    assert source_elf.read_bytes() == elf
    hooked = planned_sources(aot, source_elf, ('authored_effect',))
    # Keep all producer instructions, including delay slots and original
    # branches. Substitute only a callee dispatcher at direct calls.
    slices = []
    for name, unit, lo, hi, pin in (
        ('load_named','unit_0003.cpp',0x10caa8,0x10cb58,'a238a0ceb343f6bca5cf462a3f16cab6c3db1c97b57a5429f60dc497ab7f1fa9'),
        ('ensure_named','unit_0003.cpp',0x10cb58,0x10cb80,'12760de6c934e71e8dfb10d8a3a031dfb515b281a89316386e28b7ae9aa7d35b'),
        ('load_pack','unit_0027.cpp',0x19ecfc,0x19ee9c,'50249d268d60448b9d8013259fc79a0cc49b1db36694169934964751383a09b5'),
        ('unload_image','unit_0003.cpp',0x10d0b0,0x10d148,None),
        ('reset_images','unit_0003.cpp',0x10c5d8,0x10c638,None),
    ):
        if pin:
            assert sha256(body(original[unit],lo,hi).encode('ascii')).hexdigest()==pin
        code = body(hooked[unit],lo,hi)
        code = re.sub(r'unit_[A-Z0-9]+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+)u;',
                      r'callee(c, \1); else { c.pc = \1u;', code)
        slices.append(wrap(name,code))
    for name, unit, lo, hi, hook in (
            ('entry_tim', 'unit_0002.cpp', 0x10a3a8, 0x10a534, 'pre_tim(c)'),
            ('entry_foreign', 'unit_0003.cpp', 0x10d520, 0x10d840, 'foreign_tim(c)')):
        line = body(hooked[unit],lo,hi).splitlines()[2]
        assert line.strip()==f'ps2::at1_native_effect_assets::{hook};'
        slices.append(f'void {name}(Cpu &c) {{ {line} }}\n')
    (tmp_path/'effect_asset_slices.inc').write_text(''.join(slices))
    rt = ROOT/'upstream/runtime'
    exe = tmp_path/'atlas-ingress'
    subprocess.run([*shlex.split(os.getenv('CXX','clang++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
                    '-Wno-unused-label','-Wno-unused-parameter','-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all',*('-I'+str(path) for path in
                    (rt/'runtime/include',ROOT/'native',rt/'engine/include',tmp_path,
                     rt/'core/runtime/include',rt/'core/engine/include')),
                    str(ROOT/'tests/rendering/effects/effect_asset_ingress_cpu.cpp'),
                    str(rt/'runtime/src/at1_native_effect_assets.cpp'),'-o',str(exe)],check=True,timeout=120)
    subprocess.run([exe,*inputs],check=True,timeout=30)


def test_changed_tim_loader_is_rejected(raw_aot, tmp_path):
    original = (raw_aot / 'unit_0002.cpp').read_text()
    changed = original.replace(
        'L_0010A3A8:\n    set32(c.r[29], c.r[29].w[0] - 96u);',
        'L_0010A3A8:\n    set32(c.r[29], c.r[29].w[0] - 80u);', 1)
    assert changed != original
    assert_raw_mutations_rejected(tmp_path, [('unit_0002.cpp', changed.encode())], raw=raw_aot)
