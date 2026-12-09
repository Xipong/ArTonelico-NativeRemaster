"""Recorded Cards/Status regressions, bound to the retail sources and columns.

FreeType gives a portable width guard for the bundled face. It is not a
Windows GDI draw or visual PLAYER acceptance.
"""
from __future__ import annotations

import hashlib
import json
import math
import os
from pathlib import Path
import struct
import sys

import pytest

PROJECT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(PROJECT / 'tools'))
import compile_campaign_targets as campaign
import compile_native_ui_text as ui

GUIDE = 'Какую карточку открыть?' + '\u3000' * 18 + 'Назад'
# Each copy is a separate consumer identity, even when the original spelling
# and its hash match an already translated string elsewhere in the ELF.
VISIBLE = {
    0x92e280: ('どのカードを見ますか？' + '\u3000' * 18 + '戻るIM01', [GUIDE, '']),
    0x92e2c8: ('（なし）', ['(пусто)']),
    0x97ab20: ('武器', ['Оружие']),
    0x97ab28: ('防具', ['Броня']),
    0x960db8: ('アクセサリ', ['Аксессуар']),
    0x960ea0: ('（なし）', ['(пусто)']),
    0x960ec0: ('（なし）', ['(пусто)']),
}
# LUI and ADDIU sites in the actual Cards/Status constructors. Some low halves
# are branch/call delay slots; a different same-spelling source is not enough.
PRODUCERS = {
    0x92e280: (0x2c6650, 0x2c6658),
    0x92e2c8: (0x2c6e10, 0x2c6e14),
    0x97ab20: (0x319cc8, 0x319cd0),
    0x97ab28: (0x319cec, 0x319cf0),
    0x960db8: (0x319cfc, 0x319d00),
    0x960ea0: (0x31c3d8, 0x31c3dc),
    0x960ec0: (0x31c8f4, 0x31c8f8),
}
STATS = {
    0x84e330: ('Атк. огн.', 'Урон огнём'),
    0x84e338: ('Атк. лёд', 'Урон льдом'),
    0x84e340: ('Атк. эл.', 'Урон молнией'),
    0x84e348: ('Атк. вет.', 'Урон ветром'),
    0x84e358: ('Защ. огн.', 'Защита от огня'),
    0x84e360: ('Защ. лёд', 'Защита от льда'),
    0x84e368: ('Защ. эл.', 'Защита от молний'),
    0x84e370: ('Защ. вет.', 'Защита от ветра'),
}


def key(offset):
    return f'SLPS_256.04:ui/cstr/{offset:08x}'


@pytest.fixture(scope='module')
def authored():
    return json.loads((PROJECT / 'localization/ru-campaign/ui.targets.json').read_bytes())


@pytest.fixture(scope='module')
def retail():
    path = Path(os.environ.get('AT1_ELF', PROJECT / 'game-data/boot.elf'))
    if not path.is_file():
        pytest.skip('requires the pinned Japanese retail ELF')
    data = path.read_bytes()
    assert hashlib.sha256(data).hexdigest() == ui.BINDING['elf_sha256']
    segments = ui.load_segments(data)

    def read(address, fmt):
        size = struct.calcsize(fmt)
        offsets = [off + address - va for off, va, n, _ in segments
                   if va <= address and address + size <= va + n]
        assert len(offsets) == 1
        return struct.unpack_from(fmt, data, offsets[0])

    return data, segments, read


def test_visible_source_copies_have_their_own_translations(authored):
    for offset, (original, parts) in VISIBLE.items():
        row = authored['targets'][key(offset)]
        assert row['parts'] == parts
        assert row['source_sha256'] == hashlib.sha256(original.encode('cp932') + b'\0').hexdigest()
    for offset, (short, _) in STATS.items():
        assert authored['targets'][key(offset)]['parts'] == [short]


def test_rest_message_uses_the_embedded_dialogue_source(authored, retail):
    data, segments, read = retail
    offset = 0x93a438
    original = '『ＨＰ、ＭＰが全快した！』'.encode('cp932') + b'\0'
    source = ui.guest_address(segments, offset, len(original))
    # The message operand belongs to this retail rest script. An identical
    # spelling elsewhere in the image would be a different dialogue source.
    assert read(0x8949d0, '<3I') == (0x0001ffff, source, 0x7ffff02b)
    selected = {**authored, 'targets': {key(offset): authored['targets'][key(offset)]}}
    payload, report = ui.compile_package(data, campaign.ui_catalog(data, selected))
    target = ui.lower('«HP и MP полностью восстановлены!»', ui.font_pairs(data))
    assert report['count'] == 1
    assert payload[44:] == ui.ROW.pack(offset, len(original), len(target), 0) + original + target


def test_recorded_items_have_complete_source_bound_russian_bodies(authored):
    # 00:28 / 00:29: these Japanese bodies were visible despite the matching
    # target rows being present. Keep the exact source and compact, complete
    # meaning; the runtime flow test separately exercises their admission.
    expected = {
        0x8c52d8: (
            '真っ赤な色をした石。綺麗に見えるけど、使い方によっては爆弾になってしまうのだから恐ろしい。',
            'Ярко-красный камень. Красивый, но из него можно сделать бомбу — страшновато.'),
        0x8c5f98: (
            'シュレリア様からの借り物。中にパージャの立体図面が記録されてる。',
            'Госпожа Шурелия дала брошь на время. Внутри — объёмная схема «Парджи».'),
    }
    for offset, (source, target) in expected.items():
        row = authored['targets'][key(offset)]
        assert row['source_sha256'] == hashlib.sha256(source.encode('cp932') + b'\0').hexdigest()
        assert row['parts'] == [target]
    # Item-card categories are not menu descriptions: the subtype alone
    # identifies equipment and the material qualifier retains its meaning.
    for offset, text in ((0x92e108, 'Сырьё: сбор'), (0x92e118, 'Сырьё: синтез'),
                         (0x92e0d0, 'Аксессуар'), (0x92e0e8, 'Броня'), (0x92e138, 'Оружие')):
        assert authored['targets'][key(offset)]['parts'] == [text]


def test_skill_editorial_groups_are_short_and_mechanics_read_naturally(authored):
    import re
    rows = authored['targets']
    runtime = (PROJECT/'native/ui/text/catalog.cpp').read_text(encoding='utf-8')
    roster = runtime.split('skill_description_offsets[]={', 1)[1].split('};', 1)[0]
    offsets = [int(value,16) for value in re.findall(r'0x[0-9a-f]+',roster)]
    assert len(offsets) == 35
    for off in offsets:
        for part in rows[key(off)]['parts']:
            # Keep narrow two-word damage terms and number groups. A long,
            # indivisible clause can force an unnecessarily tiny common font.
            assert not re.search(r'[^\s]+(?:\u00a0[^\s]+){2,}', part), (key(off), part)
            assert '\u00a0' not in part or not (part.startswith('\u00a0') or part.endswith('\u00a0'))
    assert rows[key(0x8a3600)]['parts'] == [
        'Резкий удар мечом сверху. Ударная волна: средний физический урон и урон ветром.'
    ]
    assert '250\u00a0000' in rows[key(0x8a3b30)]['parts'][0]
    assert len(rows[key(0x8a3b30)]['parts']) == 2


def test_pr56_equipment_formation_and_enemy_text_has_explicit_retail_rows(authored, retail):
    data, segments, read = retail
    footers = {0x92de00: 0x2c2b68, 0x92e508: 0x2c8440, 0x92e598: 0x2c880c,
               0x942580: 0x30deb0, 0x9425b0: 0x30e644, 0x9426d0: 0x30f2c0,
               0x942720: 0x30fa64, 0x942758: 0x30fca0, 0x942868: 0x310194,
               0x942898: 0x310e10, 0x9428c8: 0x3113a0, 0x9428f0: 0x3116d4,
               0x942928: 0x311bf0,
               0x9616b8: 0x328000}
    shared_footers = {0x942898: 0x31126c, 0x9428c8: 0x311620, 0x9428f0: 0x3118d8}
    names = {0x8a8a50: 0x6ebac0, 0x8b47f0: 0x6f3de0}
    expected = {
        0x9425e8: ('装備変更', 'Сменить экипировку'),
        0x942628: ('選択IM04　キャラ切替IM05　決定IM00　戻るIM01',
                   'ВыборIM04　Смена герояIM05　ПодтвердитьIM00　НазадIM01'),
        0x942658: ('キャラ切替IM05　決定IM00　戻るIM01',
                   'Смена герояIM05　ПодтвердитьIM00　НазадIM01'),
        0x9426f8: ('レベル選択IM04　決定IM00　戻るIM01', 'УровеньIM04　ПодтвердитьIM00　НазадIM01'),
        0x960dc8: ('装備を外す', 'Снять снаряжение'),
        0x960dd8: ('装備を外す', 'Снять снаряжение'),
        0x960de8: ('グラスノ結晶を外す', 'Извлечь кристалл грасно'),
    }
    for off, pc in (*footers.items(), *shared_footers.items()):
        high, setter, low = read(pc, '<3I')
        assert high >> 16 == 0x3c05 and setter == 0x0c0b1555 and low >> 16 == 0x24a5
        addr = ((high & 0xffff) << 16) + (low & 0x7fff) - (low & 0x8000)
        assert addr == ui.guest_address(segments, off, 1)
        source = data[off:data.index(b'\0', off)].decode('cp932')
        controls = ui.tokens(source)
        assert controls[-2:] == ['IM00', 'IM01']
        if off == 0x942928:
            assert controls == ['IM06', 'IM00', 'IM01']
        if off in (0x942868, 0x942898, 0x9428c8, 0x9428f0):
            assert controls[:-2] == (['IM04', 'IM05'] if off == 0x9428f0 else ['IM04'])
        parts = authored['targets'][key(off)]['parts']
        assert parts[-3:] == ['　Подтвердить', '　Назад', '']
        expected[off] = source, ''.join(p+t for p, t in zip(parts, [*controls, ''], strict=True))
    for off, field in names.items():
        assert read(field, '<I') == (ui.guest_address(segments, off, 7),)
        expected[off] = 'にょ？', 'Нё?'
    selected = {**authored, 'targets': {key(off): authored['targets'][key(off)] for off in expected}}
    payload, report = ui.compile_package(data, campaign.ui_catalog(data, selected))
    assert report['count'] == len(expected)
    pairs = ui.font_pairs(data)
    cursor = 44
    seen = set()
    for _ in expected:
        off, ns, nt, flags = ui.ROW.unpack_from(payload, cursor)
        cursor += ui.ROW.size
        source, target = expected[off]
        assert flags == 0 and payload[cursor:cursor+ns] == source.encode('cp932') + b'\0'
        cursor += ns
        assert payload[cursor:cursor+nt] == ui.lower(target, pairs)
        cursor += nt
        seen.add(off)
    assert seen == expected.keys() and cursor == len(payload)


def test_cards_and_equipment_labels_keep_their_retail_source_identity(authored, retail):
    data, segments, read = retail
    expected = {
        # Cards item use effect and monster appearance/trophy headings.
        0x92e230: ('使用効果', 'Эффект', [(0x2c5f44, 0x2c5f50)]),
        0x92e240: ('装備効果', 'Эффект экипировки', [(0x2c5f90, 0x2c5f94)]),
        0x92e2d8: ('出現場所', 'Где встречается', [(0x2c7a00, 0x2c7a04)]),
        0x92e2e8: ('ドロップアイテム', 'Трофеи', [(0x2c7b38, 0x2c7b3c)]),
        # Upgrade and crafting confirmation lists.
        0x9425f8: ('パワード', 'Усиление', [(0x30ea3c, 0x30ea40), (0x30f088, 0x30f08c)]),
        0x960c00: ('はい', 'Да', [(0x315a18, 0x315a1c)]),
        0x960c08: ('いいえ', 'Нет', [(0x315a2c, 0x315a30)]),
        # Status wardrobe and crafting detail widgets.
        0x960da8: ('コスチューム', 'Костюмы', [(0x319be0, 0x319be4)]),
        0x960eb0: ('始めは歌わない', 'Не петь в начале', [(0x31c54c, 0x31c550)]),
        0x960f08: ('グラスノ結晶', 'Кристалл грасно', [(0x31f530, 0x31f534)]),
        0x960f28: ('新しいアイテム', 'Новый предмет', [(0x31fe48, 0x31fe4c)]),
        0x960f38: ('古いアイテム', 'Прежний предмет', [(0x31fe50, 0x31fe54)]),
    }
    selected = {**authored, 'targets': {key(off): authored['targets'][key(off)] for off in expected}}
    payload, report = ui.compile_package(data, campaign.ui_catalog(data, selected))
    assert report['count'] == report['direct_candidates'] == len(expected)
    pairs = ui.font_pairs(data)
    cursor = 44
    emitted = set()
    for _ in expected:
        off, ns, nt, flags = ui.ROW.unpack_from(payload, cursor)
        cursor += ui.ROW.size
        source, target, producers = expected[off]
        assert flags == 0
        assert payload[cursor:cursor+ns] == source.encode('cp932') + b'\0'
        assert payload[cursor+ns:cursor+ns+nt] == ui.lower(target, pairs)
        cursor += ns + nt
        for hi_pc, lo_pc in producers:
            high, = read(hi_pc, '<I')
            low, = read(lo_pc, '<I')
            assert high >> 26 == 15 and low >> 26 == 9  # LUI; ADDIU
            assert (high >> 16) & 31 == (low >> 21) & 31
            pointer = ((high & 0xffff) << 16) + (low & 0x7fff) - (low & 0x8000)
            assert pointer == ui.guest_address(segments, off, ns)
        emitted.add(off)
    assert emitted == expected.keys() and cursor == len(payload)

    # Both effect labels reach one item-card slot. The comparison panel
    # switches the same descriptor between the new and previous item.
    assert read(0x2c5f98, '<I') == (0xadcf02e8,)
    assert read(0x31fee0, '<I') == (0xae350078,)
    assert read(0x31ff00, '<I') == (0xae360078,)

    # Both cards forward their descriptors. The shared list stores the
    # option's pointer in the widget, then renders through the same draw path.
    for site, callee in (
        (0x2c6360, 0x11e3d4), (0x2c7dc0, 0x11e3d4), (0x11e4e0, 0x119060),
        (0x30ea90, 0x2bebb8), (0x30f0dc, 0x2bebb8), (0x315a54, 0x2bebb8),
        (0x2bedb8, 0x11e274), (0x11e2a8, 0x11e0ec), (0x2bedec, 0x119060),
        (0x31c61c, 0x142ca8), (0x142400, 0x11e274), (0x1425f4, 0x1163b0),
        (0x31f6f4, 0x119060), (0x31ff24, 0x1163b0),
        (0x119074, 0x1163b0), (0x1163ec, 0x116588), (0x117638, 0x13233c),
    ):
        assert read(site, '<I') == (0x0c000000 | (callee >> 2),)


def test_battle_skill_description_and_hp_label_source_rows(authored, retail):
    expected = {
        0x8a3600: ('高速で剣を振り下ろし、衝撃波で対象に物理＋風属性の中ダメージ。',
                   'Резкий удар мечом сверху. Ударная волна: средний физический урон и урон ветром.'),
        0x84e7a8: ('消費ＨＰ', 'Расход HP'),
        0x9622c0: ('自動発動スキル', 'Автонавык'),
        0x9622d0: ('回復スキル', 'Лечение'),
        0x9622e0: ('消費ＨＰ', 'Цена HP'),
    }
    data, segments, read = retail
    for offset, (original, translated) in expected.items():
        source = original.encode('cp932') + b'\0'
        row = authored['targets'][key(offset)]
        assert data[offset:offset+len(source)] == source
        assert row['source_sha256'] == hashlib.sha256(source).hexdigest()
        assert row['parts'] == [translated]
    selected = {**authored, 'targets': {key(off): authored['targets'][key(off)] for off in expected}}
    payload, report = ui.compile_package(data, campaign.ui_catalog(data, selected))
    assert report['count'] == len(expected)
    pairs = ui.font_pairs(data)
    cursor = 44
    for _ in expected:
        off, ns, nt, flags = ui.ROW.unpack_from(payload, cursor)
        cursor += ui.ROW.size
        source, target = payload[cursor:cursor+ns], payload[cursor+ns:cursor+ns+nt]
        cursor += ns+nt
        assert not flags and source == expected[off][0].encode('cp932')+b'\0'
        assert target == ui.lower(expected[off][1], pairs)
    assert cursor == len(payload)
    # Three branches of the Skill-card constructor replace the descriptor's
    # source pointer before the list draw; the HP value lives in the next row.
    label_slot = 0x435f90 + 11 * 48 + 24
    assert read(label_slot, '<I') == (ui.guest_address(segments, 0x84e7a8, 1),)
    for off, pc, store in ((0x9622c0, 0x32a12c, 0x32a138),
                           (0x9622d0, 0x32a13c, 0x32a148),
                           (0x9622e0, 0x32a164, 0x32a16c)):
        high, low = read(pc, '<2I')
        assert high >> 16 == 0x3c0f and low >> 16 == 0x25ef
        immediate, = struct.unpack('<h', struct.pack('<H', low & 0xffff))
        assert ((high & 0xffff) << 16) + immediate == ui.guest_address(segments, off, 1)
        assert read(store, '<I') == ({0x32a138: 0xadcf0228, 0x32a148: 0xadcf61b8,
                                      0x32a16c: 0xae0f0228}[store],)
    assert read(0x32a174, '<I') == (0x0c061042,)  # read cost, not a text renderer
    assert read(0x32a190, '<2I') == (0x0c046418, 0x24a55f90)  # draw template 0x435f90
    assert read(0x119074, '<I') == (0x0c0458ec,)  # shared descriptor list
    # The body uses a different descriptor in the same draw list. Its
    # initializer sets 9 columns and a 6 px gap, independently of the text.
    assert read(0x1cf51c, '<I') == (0x0c0ca804,)
    assert read(0x32a090, '<I') == (0x0c060f8f,) and read(0x183e40, '<I') == (0x8c820014,)
    assert read(0x32a098, '<I') == (0xae020198,) and 0x435f90 + 0x198 == 0x436110 + 24
    assert read(0x329fc0, '<3I') == (0x3c0e0043, 0x240f0609, 0xadcf6120)
    assert read(0x436110 + 4, '<2h') == (13, 83)
    import re
    runtime = (PROJECT/'native/ui/text/catalog.cpp').read_text(encoding='utf-8')
    roster = runtime.split('skill_description_offsets[]={', 1)[1].split('};', 1)[0]
    offsets = [int(value,16) for value in re.findall(r'0x[0-9a-f]+',roster)]
    assert len(offsets)==35 and offsets==sorted(set(offsets))
    assert 0x8a3600 in offsets and 0x8a35f0 not in offsets
    for off in offsets:
        row=authored['targets'][key(off)]
        end=data.index(b'\0',off,off+4096)
        assert row['source_sha256']==hashlib.sha256(data[off:end+1]).hexdigest()


def test_skill_semantic_groups(authored, retail, tmp_path):
    # Verify the actual bundled, source-bound text and the UI-only marker.
    # All visible text is still compiled by the common package builder.
    data, _, _ = retail
    pairs = ui.font_pairs(data)
    assert ui.lower('А\u00a0Б', pairs) == ui.lower('А', pairs)[:-1] + ui.JOIN_SPACE_PAIR + ui.lower('Б', pairs)
    for bad in ('\u00a0А', 'А\u00a0', 'А\u00a0 Б', 'А\u00a0\u00a0Б', 'А\u00a0CRБ', 'А\u00a0БIM01'):
        with pytest.raises(ValueError, match='nonbreaking space'):
            ui.lower(bad, pairs)
    with pytest.raises(ValueError, match='collides'):
        ui.lower('А\u00a0Б', set(pairs) | {ui.JOIN_SPACE_PAIR})
    import re
    runtime = (PROJECT/'native/ui/text/catalog.cpp').read_text(encoding='utf-8')
    roster = runtime.split('skill_description_offsets[]={', 1)[1].split('};', 1)[0]
    offsets = [int(value,16) for value in re.findall(r'0x[0-9a-f]+',roster)]
    selected = {**authored, 'targets': {key(off): authored['targets'][key(off)] for off in offsets}}
    compiled, report = ui.compile_package(data, campaign.ui_catalog(data, selected))
    assert report['count'] == 35
    cursor = 44
    for _ in offsets:
        off, ns, nt, flags = ui.ROW.unpack_from(compiled, cursor)
        cursor += ui.ROW.size + ns
        target = compiled[cursor:cursor+nt]
        cursor += nt
        assert flags == 0
        assert target.count(ui.JOIN_SPACE_PAIR) == sum(
            part.count('\u00a0') for part in selected['targets'][key(off)]['parts'])
    assert cursor == len(compiled)
    assert '\u00a0' not in authored['targets'][key(0x8a35f0)]['parts'][0]
    assert len(authored['targets'][key(0x8a3b30)]['parts']) == 2  # preserve stock CR/control partition

    # Measure the entire actual default-face corpus using the production
    # planner and integer per-glyph FreeType estimates. No screenshots or
    # hand-picked fake widths stand in for the installed catalogue.
    import shlex
    import subprocess
    ImageFont = pytest.importorskip('PIL.ImageFont')
    profiles = json.loads((PROJECT/'assets/fonts/profiles.json').read_bytes())
    profile = next(p for p in profiles['profiles'] if p['id']==profiles['default_profile'])
    font_path = PROJECT/profile['file']
    assert hashlib.sha256(font_path.read_bytes()).hexdigest()==profile['sha256']
    face = ImageFont.truetype(str(font_path),profile['em_height_px'])
    owned = {pair:ch for ch,pair in (ui.VIRTUAL_ASCII | ui.VIRTUAL_PUNCTUATION).items()}
    owned.update({ch.encode('cp932'):ch for ch in ui.RUSSIAN})
    owned[ui.JOIN_SPACE_PAIR]=' '
    inputs = [str(len(offsets))]
    for row in campaign.ui_catalog(data, selected)['records']:
        off=int(row['offset_hex'],16)
        raw=ui.lower(row['ru'],pairs)
        assert len(raw)%2==1 and len(raw)<=511
        inputs.extend((str(off),str((len(raw)-1)//2)))
        for at in range(0,len(raw)-1,2):
            pair=raw[at:at+2]
            ch=owned.get(pair)
            if pair==b'CR':
                advance=ink=0
            elif ch is None:
                advance,ink=24,0 if pair==b'\x81\x40' else 24
            else:
                advance=max(1,math.floor(face.getlength(ch)+0.5))
                ink=0 if ch==' ' else min(24,max(0,face.getbbox(ch,anchor='ls')[2]+1))
            inputs.extend(map(str,(int.from_bytes(pair,'big'),ord(ch) if ch else 0,advance,ink)))
    binary=tmp_path/'skill-readability'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O2',
                    str(PROJECT/'tests/ui/skill_readability_cpu.cpp'),'-o',str(binary)],check=True,timeout=90)
    result=subprocess.run([str(binary)],input=' '.join(inputs),capture_output=True,text=True,timeout=20)
    assert result.returncode==0, result.stdout+result.stderr


def test_retail_producers_and_package_keep_exact_sources_and_back_icon(authored, retail):
    data, segments, read = retail
    selected = {**authored, 'targets': {key(off): authored['targets'][key(off)] for off in VISIBLE}}
    catalog = campaign.ui_catalog(data, selected)
    payload, report = ui.compile_package(data, catalog)
    assert report['count'] == len(VISIBLE)
    pairs = ui.font_pairs(data)
    cursor = 44
    emitted = set()
    for _ in range(report['count']):
        off, ns, nt, flags = ui.ROW.unpack_from(payload, cursor)
        cursor += ui.ROW.size
        original, target = payload[cursor:cursor + ns], payload[cursor + ns:cursor + ns + nt]
        cursor += ns + nt
        assert flags == 0
        assert original == VISIBLE[off][0].encode('cp932') + b'\0'
        translation = GUIDE + 'IM01' if off == 0x92e280 else VISIBLE[off][1][0]
        assert target == ui.lower(translation, pairs)
        if off == 0x92e280:
            # 戻る belongs to this same guide, before its protected button token.
            assert target.endswith(ui.lower('Назад', pairs)[:-1] + b'IM01\0')
            assert target.count(b'IM01') == 1
        upper_pc, lower_pc = PRODUCERS[off]
        high, = read(upper_pc, '<I')
        low, = read(lower_pc, '<I')
        assert high >> 26 == 15 and low >> 26 == 9  # LUI; ADDIU
        register = (high >> 16) & 31
        assert (low >> 21) & 31 == register == (low >> 16) & 31
        signed_low, = struct.unpack('<h', struct.pack('<H', low & 0xffff))
        pointer = ((high & 0xffff) << 16) + signed_low
        assert pointer == ui.guest_address(segments, off, ns)
        emitted.add(off)
    assert emitted == VISIBLE.keys() and cursor == len(payload)


def test_element_labels_leave_room_for_three_digit_values(authored, retail):
    ImageFont = pytest.importorskip('PIL.ImageFont')
    _, segments, read = retail
    profiles = json.loads((PROJECT / 'assets/fonts/profiles.json').read_bytes())
    profile = next(p for p in profiles['profiles'] if p['id'] == profiles['default_profile'])
    font_path = PROJECT / profile['file']
    if not font_path.is_file():
        pytest.skip('requires the bundled default TTF')
    assert hashlib.sha256(font_path.read_bytes()).hexdigest() == profile['sha256']
    font = ImageFont.truetype(str(font_path), profile['em_height_px'])
    # Type-15 defaults to 18px when widget +20 is zero. Both source scale
    # constants are 1; preserve this source geometry and the profile's em.
    assert read(0x117178, '<I') == (0x240f0012,)
    assert read(0x56e288, '<2f') == (1.0, 1.0)
    cell = 18
    digit_widths = []
    for n in range(10):
        u0, u1 = read(0x40ce90 + n * 20 + 2, '<h2xh')
        digit_widths.append(u1 - u0 + 1)
    assert digit_widths == [12] * 10

    def ink_right(text, face=font):
        # The glyph producer measures separately (no pair kerning), with
        # integral advances and its shared one-texel proportional inset.
        pen = 0
        right = 0
        for char in text:
            bounds = face.getbbox(char, anchor='ls')
            right = max(right, pen + bounds[2] + 1)
            pen += math.floor(face.getlength(char) + 0.5)
        return right * cell / 24

    # Skill card uses the same type-15 label and cell size, but has a
    # separate two-digit type-20 cost. Retain the original number anchor.
    label, number = 0x4361a0, 0x4361d0
    assert read(label + 12, '<3I') == (15, 0, 0)
    assert read(number + 12, '<2I') == (20, 99)
    available = read(number + 4, '<h')[0] - read(label + 4, '<h')[0] - 2 * max(digit_widths)
    for candidate in profiles['profiles']:
        path = PROJECT / candidate['file']
        assert hashlib.sha256(path.read_bytes()).hexdigest() == candidate['sha256']
        face = ImageFont.truetype(str(path), candidate['em_height_px'])
        assert ink_right(authored['targets'][key(0x9622e0)]['parts'][0], face) + 2 <= available
        if candidate['id'] == 'pt-serif-caption':
            assert ink_right(authored['targets'][key(0x84e7a8)]['parts'][0], face) > available

    source_map = {ui.guest_address(segments, off, 1): off for off in STATS}
    # Status, equipment comparison, and its alternate page share the strings
    # but have different widget spacing and element order.
    for begin, end in ((0x41a240, 0x41a9c0), (0x423360, 0x423a20), (0x423f00, 0x424560)):
        seen = set()
        for widget in range(begin, end, 48):
            source, = read(widget + 24, '<I')
            if source not in source_map:
                continue
            off = source_map[source]
            assert read(widget, '<I') == (0xc265b0,)
            assert read(widget + 12, '<3I') == (15, 0, 0)
            assert read(widget + 48, '<I') == (0x40ce90,)
            kind, maximum = read(widget + 48 + 12, '<2I')
            assert kind in (20, 28) and maximum == 999
            x, = read(widget + 4, '<h')
            number_x, = read(widget + 48 + 4, '<h')
            available = number_x - x - len(str(maximum)) * max(digit_widths)
            short = authored['targets'][key(off)]['parts'][0]
            assert ink_right(short) + 2 <= available, (key(off), short, available)
            # The recorded longer wording must trip this same guard.
            assert ink_right(STATS[off][1]) > available
            seen.add(off)
        assert seen == STATS.keys()
