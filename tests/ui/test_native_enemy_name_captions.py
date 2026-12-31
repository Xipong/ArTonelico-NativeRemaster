"""Retail actor selection, all five source atlases and the Days One screen draw."""
import hashlib
import os
from pathlib import Path
import struct
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import build_native_labels as labels
import export_loose_resources as loose
import program_image
from caption_catalog import minimal_catalog
from ui_component import ASAN, CORE, component, run_native


ATLAS_HASHES = (
    '46e71bf5f6462afac1696928b5effde4c6217a056181b8a94caa84934f521459',
    '4fe487a4474bd9c0d5b4cb4be1cd38ae1c620a3c170787ff594f7675dbe188b3',
    '764ab015eefb7be86244fdf779a37ddfe736f4bd07e82bd1ad470e8eb7447b17',
    'd78c149035a82c6ea583d217f1481dffa12635d86754019a5e0f292c0c17cbab',
    '5fdf964fb4e8de21b6c708c515aadd491f7d0813b0d9d85eb13f65089ac73191',
)


def test_native_enemy_name_captions(tmp_path):
    inputs = [os.environ.get(key) for key in ('AT1_INSTALLED_TEST_DATA', 'AT1_GENERATED')]
    if not all(inputs):
        pytest.skip('requires installed game data and original AOT')
    data, aot = map(Path, inputs)
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    installed = program_image.read_directory(data)
    assert installed == elf.read_bytes()
    profile, digest = labels.profile()
    prefix = labels.binding_header(installed, profile, digest)

    files, _ = loose.snapshot(data)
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

    # A minimal caption catalog supplies the same pinned outline file as release.
    catalog = tmp_path / 'enemy.at1labels'
    minimal_catalog(catalog, profile, digest, menu=False)
    binary = component('native_enemy_name_captions', 'native/at1_texture_labels.cpp',
                       includes=(tmp_path, *CORE), compiler='c++').build(tmp_path / 'enemy-caption')
    for mode, environment, counts in (
        ('japanese', {}, 'translated=0 stock=146'),
        ('localized', {'PS2_AT1_NATIVE_LABELS': str(catalog)}, 'translated=135 stock=11'),
    ):
        run_native(binary, elf, mode, environment=ASAN | environment, drop_prefixes=('PS2_',),
                   expect=('ENEMY SOURCE PASS ' + counts,), timeout=60)
