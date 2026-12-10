"""Actual name/UI/desktop/HSE compilation prefix; no GPU or game execution."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import os
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from native_compilation_fixture import compilation, assert_raw_mutations_rejected
from native_fixture_build import NativeProgram, SANITIZERS
from ui_source_oracle import observer_prefix


@pytest.fixture(scope='module')
def predecessor():
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    product=compilation('texture_label',elf=elf)
    sources = {name: product.files[name].decode()
               for name in ('unit_0001.cpp', 'unit_0005.cpp', 'unit_0006.cpp')}
    return sources, product.stages['texture_label'], elf.read_bytes(), product


def test_composed_caption_binding_authenticates_current_sources(predecessor, tmp_path):
    sources, metadata, _, product = predecessor
    assert metadata['source_bindings'] == {'caption_draw': '001147E8', 'startup': '00118B90'}
    assert sources['unit_0005.cpp'].count('#include "at1_texture_label_bindings.hpp"') == 1
    assert sources['unit_0006.cpp'].count('#include "at1_texture_label_startup.hpp"') == 1
    for name in metadata['assets']:
        (tmp_path/name).write_bytes(product.files[name])
    binary = NativeProgram(
        sources=('tests/ui/native_caption_binding_identity.cpp', 'tests/ui/native_caption_binding_startup.cpp'),
        includes=(tmp_path, 'native', 'upstream/runtime/runtime/include'),
        flags=('-O1', *SANITIZERS),
    ).build(tmp_path/'binding')
    subprocess.run([binary], check=True, timeout=30)
    duplicate = '#include "at1_texture_label_bindings.hpp"\n' + sources['unit_0005.cpp']
    assert_raw_mutations_rejected(tmp_path,[('unit_0005.cpp',duplicate.encode())],raw=product.origin)


@pytest.mark.parametrize('change', ('missing-ui', 'duplicate-ui', 'moved-ui',
                                  'wide-argument', 'mutating-store', 'missing-target', 'duplicate-row', 'body'))
def test_changed_actual_packet_or_owner_is_refused(predecessor, change, tmp_path):
    sources, _, _, product = predecessor
    source = sources['unit_0005.cpp']
    observer = observer_prefix(0x1163e4, product.files, product.original)
    assert source.count(observer) == 1
    if change == 'missing-ui':
        changed = source.replace(observer, '', 1)
    elif change == 'duplicate-ui':
        changed = source.replace(observer, observer * 2, 1)
    elif change == 'moved-ui':
        changed = source.replace('L_001163E4:\n' + observer, 'L_001163E4:\n', 1)
        changed = changed.replace('L_001147E8:\n', 'L_001147E8:\n' + observer, 1)
        assert changed.count(observer) == 1
    elif change == 'wide-argument':
        old = 'ps2::at1_widescreen::session().party_panel_xyz(c, c.r[17].w[0], c.r[14].d[0])'
        assert old in source
        changed = source.replace(old, old.replace('c.r[17]', 'c.r[16]'), 1)
    elif change == 'mutating-store':
        store = '    st64((c.r[13].w[0] + 48u), c.r[14].d[0]);\n'
        expression = 'ps2::at1_widescreen::session().party_panel_xyz(c, c.r[17].w[0], c.r[14].d[0])'
        begin, end = source.index('L_001147E8:\n'), source.index('L_00114A28:\n')
        body = source[begin:end]
        assert body.count(store) == 1
        changed = source[:begin] + body.replace(store, store.replace('c.r[14].d[0]', expression), 1) + source[end:]
    elif change == 'missing-target':
        call = observer_prefix(0x11715c, product.files, product.original)
        assert '.items_target_observe(' in call
        assert source.count(call) == 1
        changed = source.replace(call, '', 1)
    elif change == 'duplicate-row':
        call = next(line + '\n' for line in source.splitlines() if 'Seam::row_rendered,' in line)
        changed = source.replace(call, call * 2, 1)
    else:
        changed = source.replace('L_001147E8:\n', 'L_001147E8:\n    c.budget -= 1;\n', 1)
    assert changed != source
    assert_raw_mutations_rejected(tmp_path,[('unit_0005.cpp',changed.encode())],raw=product.origin)
