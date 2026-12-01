"""Retail actor selection, all five source atlases and the Days One screen draw."""
import hashlib
import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import zlib

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import build_native_labels as labels
import export_loose_resources as loose
import instrument_texture_label_units as binding


ATLAS_HASHES = (
    '46e71bf5f6462afac1696928b5effde4c6217a056181b8a94caa84934f521459',
    '4fe487a4474bd9c0d5b4cb4be1cd38ae1c620a3c170787ff594f7675dbe188b3',
    '764ab015eefb7be86244fdf779a37ddfe736f4bd07e82bd1ad470e8eb7447b17',
    'd78c149035a82c6ea583d217f1481dffa12635d86754019a5e0f292c0c17cbab',
    '5fdf964fb4e8de21b6c708c515aadd491f7d0813b0d9d85eb13f65089ac73191',
)


def test_native_enemy_name_captions(tmp_path):
    inputs = [os.environ.get(key) for key in ('AT1_ELF', 'AT1_LABEL_RPK', 'AT1_GENERATED')]
    if not all(inputs):
        pytest.skip('requires retail ELF, RPK and original AOT')
    elf, rpk, aot = map(Path, inputs)
    profile, digest = labels.profile()
    prefix = binding.prefix(elf.read_bytes(), profile, digest)

    files, _ = loose.snapshot(elf, rpk)
    atlases = dict(files)
    for sheet, expected in enumerate(ATLAS_HASHES, 1):
        atlas = atlases[f'fpack/battle.fp/res/TIM/battle/ENEMYNAME{sheet}.tm2']
        assert hashlib.sha256(atlas).hexdigest() == expected
        assert struct.unpack_from('<HH', atlas, 36) == (256, 256)

    path = aot / 'unit_0081.cpp'
    original = path.read_text().split('L_00304914:\n', 1)[1].split('L_00304964:\n', 1)[0].splitlines()
    assert '0x00304964u' in original[-1] and '0x00119060u' in original[-1]
    assert 'c.r[5].d[0] = c.r[19].d[0]' in original[-1]
    alternate = (aot / 'unit_008A.cpp').read_text().split('L_0032B4C8:\n', 1)[1].split('L_0032B504:\n', 1)[0]
    assert '0x0032B504u' in alternate and '0x00119060u' in alternate
    caller = '\n'.join(original[:-1])
    (tmp_path / 'enemy-caption-source.inc').write_text(
        prefix + '\nvoid incoming_enemy_name(ps2::Cpu &c) { using namespace ps2;\n' + caller +
        '\n c.r[5].d[0]=c.r[19].d[0]; c.r[31].d[0]=0x304964;\n}\n')

    # A minimal, signed catalog includes the production glyph masks at every
    # size consumed by the enemy name and keeps the fixture independent of menu edits.
    font, _, _ = labels.font_asset(labels.FONT_FILE, {11, 12, 13, 14, 19, 24})
    row = profile['labels'][0]
    text = 'Тест'.encode()
    payload = (labels.HEADER.pack(labels.MAGIC2, bytes.fromhex(profile['elf_sha256']), bytes.fromhex(digest), 1)
               + font + struct.pack('<III6iI', 1, 0, int(row['sprite'], 16), 24, 24, 0, 0,
                                    *row['size'], len(text)) + text)
    catalog = tmp_path / 'enemy.at1labels'
    catalog.write_bytes(payload + struct.pack('<I', zlib.crc32(payload)))

    binary = tmp_path / 'enemy-caption'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O1', '-g', '-Wall', '-Wextra',
                    '-Werror', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I' + str(tmp_path), '-I' + str(ROOT / 'native'),
                    '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    str(ROOT / 'tests/ui/native_enemy_name_captions_cpu.cpp'),
                    str(ROOT / 'native/at1_texture_labels.cpp'), '-o', str(binary)], check=True, timeout=120)
    env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
    env['ASAN_OPTIONS'] = 'detect_leaks=0:halt_on_error=1'
    stock = subprocess.check_output([str(binary), str(elf), 'japanese'], env=env, text=True, timeout=60)
    assert 'ENEMY SOURCE PASS translated=0 stock=146' in stock
    native = subprocess.check_output([str(binary), str(elf), 'localized'],
                                     env=env | {'PS2_AT1_NATIVE_LABELS': str(catalog)}, text=True, timeout=60)
    assert 'ENEMY SOURCE PASS translated=135 stock=11' in native
    print(native.strip())
