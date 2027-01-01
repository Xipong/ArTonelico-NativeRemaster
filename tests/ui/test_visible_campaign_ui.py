"""Recorded Cards/Status regressions, bound to the retail sources and columns.

FreeType gives a portable width guard for the bundled face. It is not a
Windows GDI draw or visual PLAYER acceptance.
"""
from __future__ import annotations

import hashlib
import json
import math
import os
import re
from pathlib import Path
import struct
import sys

import pytest

PROJECT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(PROJECT / 'tools'))
from aot_stage import retail_image
import compile_campaign_targets as campaign
import compile_native_ui_text as ui
import program_image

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
    image = retail_image(data)

    def read(address, fmt):
        return struct.unpack(fmt, image.read(address, struct.calcsize(fmt)))

    return data, image, read


def test_secret_cards_bind_both_panels(authored, retail):
    data, image, read = retail
    # The translated list at +12 does not supply the right-hand panel.
    for index in range(99):
        title, _, detail, listed = read(0x6ec328 + 16 * index, '<4I')
        for address in (title, detail, listed):
            offset = image.offset(address, 1)
            raw = data[offset:data.index(b'\0', offset) + 1]
            row = authored['targets'][key(offset)]
            assert row['source_sha256'] == hashlib.sha256(raw).hexdigest()
            assert len(row['parts']) == len(ui.tokens(raw[:-1].decode('cp932'))) + 1
            assert re.search('[А-Яа-яЁё]', ''.join(row['parts']))
            # The detail heading has a plain serial number, independent of
            # the list entry's alternate-font command (e.g. #12).
            if address == title and (serial := re.search(r'[０-９]+$', raw[:-1].decode('cp932'))):
                assert row['parts'][-1].endswith(f' {int(serial[0])}'), key(offset)


@pytest.fixture(scope='module')
def skill_offsets():
    # Independent baseline, also usable for editorial tests without game data.
    # The runtime derives this roster from the skill records instead.
    return [
        0x8a3568, 0x8a35b0, 0x8a3600, 0x8a3650, 0x8a36b0, 0x8a3700, 0x8a3758,
        0x8a37b8, 0x8a3808, 0x8a3850, 0x8a38a8, 0x8a3900, 0x8a3958, 0x8a3998,
        0x8a39d8, 0x8a3a30, 0x8a3a88, 0x8a3ad8, 0x8a3b30, 0x8a3b98, 0x8a3bf8,
        0x8a3c50, 0x8a3ca8, 0x8a3cf8, 0x8a3d50, 0x8a3da8, 0x8a3e00, 0x8a3e50,
        0x8a3e98, 0x8a3ed0, 0x8a3f18, 0x8a3f58, 0x8a3fb0, 0x8a4008, 0x8a4058,
    ]


def compiled_rows(authored, data, offsets):
    """Match the entire serialized package, including unique ELF identities and lengths."""
    selected = {key(off): authored['targets'][key(off)] for off in offsets}
    catalog = campaign.ui_catalog(data, {**authored, 'targets': selected})
    payload, report = ui.compile_package(data, catalog)
    assert report['count'] == len(offsets)
    pairs = ui.font_pairs(data)
    rows = {}
    wire = bytearray(ui.MAGIC + hashlib.sha256(data).digest() + struct.pack('<I', len(offsets)))
    for row in catalog['records']:
        off = int(row['offset_hex'], 16)
        assert off in offsets and off not in rows
        ja, ru = offsets[off][:2] if isinstance(offsets, dict) else (row['ja'], row['ru'])
        source = ja.encode('cp932') + b'\0'
        target = ui.lower(ru, pairs)
        assert data[off:off+len(source)] == source
        assert hashlib.sha256(source).hexdigest() == selected[key(off)]['source_sha256']
        wire += ui.ROW.pack(off, len(source), len(target), 0) + source + target
        rows[off] = source, target
    assert rows.keys() == set(offsets)
    assert payload == wire
    return rows, report


def assert_source_pointer(retail, off, size, upper, lower, *, same_destination=False):
    _, image, read = retail
    high, = read(upper, '<I')
    low, = read(lower, '<I')
    assert high >> 26 == 15 and low >> 26 == 9  # LUI, ADDIU
    register = (high >> 16) & 31
    assert (low >> 21) & 31 == register
    if same_destination:
        assert (low >> 16) & 31 == register
    pointer = ((high & 0xffff) << 16) + (low & 0x7fff) - (low & 0x8000)
    assert pointer == image.address(off, size)


def test_visible_source_copies_have_their_own_translations(authored):
    for offset, (original, parts) in VISIBLE.items():
        row = authored['targets'][key(offset)]
        assert row['parts'] == parts
        assert row['source_sha256'] == hashlib.sha256(original.encode('cp932') + b'\0').hexdigest()
    for offset, (short, _) in STATS.items():
        assert authored['targets'][key(offset)]['parts'] == [short]


def test_crafting_static_prompt_families_use_the_campaign_package(authored, retail):
    data, image, _ = retail
    # Four nine-entry retail prompt groups: the default speaker and three
    # character voices. Formatted messages use a different producer path.
    active = set()
    for pos in range(0x7bcfa8, 0x7bd038, 4):
        pointer, = struct.unpack_from('<I', data, pos)
        offset, = [
            file_start + pointer - va
            for file_start, va, size in image.segments
            if va <= pointer < va + size
        ]
        end = data.index(0, offset)
        original = data[offset:end].decode('cp932')
        if '%s' not in ui.tokens(original):
            active.add(offset)
    assert len(active) == 28 and 0x960508 in active
    active.update((0x9609e8, 0x960a88, 0x960aa8, 0x960ac8, 0x960ae0))
    # The actual decision selector expands the stock action plates and
    # installs the three options through this shared source constructor.
    assert struct.unpack_from('<4I', data, 0x314c94 - 0xff000) == (
        0x240f0157, 0xacaf0010, 0xacaf0040, 0xacaf0070)
    for address, lower in ((0x314cb8, 0xfaa8), (0x314ccc, 0xfac8), (0x314ce0, 0xfae0)):
        assert struct.unpack_from('<2I', data, address - 0xff000) == (0x3c0f00a6, 0x25ef0000|lower)

    rows, _ = compiled_rows(authored, data, active)
    for source, target in rows.values():
        assert source != target


def test_later_crafting_prompt_sources_and_crystal_table(authored, retail):
    data, image, read = retail
    prompts = {
        0xa5fc10: [(0x315cf0, 0x315cf8)],
        0xa5fc48: [(0x3166e4, 0x3166ec)],
        0xa5fc60: [(0x316d9c, 0x316da4)],
        0xa5fcc0: [(0x317bcc, 0x317bd4), (0x318004, 0x31800c)],
        0xa5fd08: [(0x3180d0, 0x3180d8), (0x318134, 0x31813c)],
        0xa5fd50: [(0x318220, 0x318228)],
        0xa5fd98: [(0x318b0c, 0x318b14)],
    }
    for source, edges in prompts.items():
        for hi, lo in edges:
            assert read(hi, '<I')[0] == 0x3c0500a6
            assert read(lo, '<I')[0] == 0x24a50000 | (source & 65535)
            assert read(hi+4, '<I')[0] == 0x0c000000 | (0x2c5554 // 4)
    crystals = program_image.split(data)['database/crystals.at1db']
    assert crystals == image.read(0x7056c8, 340 * 68)
    records = list(struct.iter_unpack('<I4xHHH42xh6xI', crystals))
    names = {row[0]-0xff000 for row in records}
    descriptions = {row[-1]-0xff000 for row in records}
    assert len(names) == 340 and len(descriptions) == 335
    # The retail prose mislabels two song crystals as equipment (#483).
    # Read the installation slot from each crystal, not from its help text.
    categories = ('[Для красной магии]', '[Для синей магии]', '[Для зелёной магии]', '[Для экипировки]')
    for i, (_, effect, magnitude, slot, modifier, description) in enumerate(records):
        off = description - 0xff000
        parts = authored['targets'][key(off)]['parts']
        assert parts[0] == categories[slot], key(off)
        if i == 319:  # Cosmic Diamond
            assert modifier == -30
            assert parts[1] == 'Снижает GD красной песни на 30.'
        if i == 339:  # Seraph Sphere
            assert (effect, magnitude) == (28, 200)
            assert parts[1] == 'Усиливает эффект синей магии на 200%.'
    for off in names | descriptions:
        # Fullwidth numbers, units and symbols occupy one complete Japanese
        # cell apiece next to the stock quantity and crystal model.
        for part in authored['targets'][key(off)]['parts']:
            assert not any('\uff01' <= ch <= '\uff5e' for ch in part), key(off)
    rows, _ = compiled_rows(authored, data, names | descriptions | {p-0xff000 for p in prompts})
    for source,target in rows.values():
        assert source != target


def test_song_and_item_prompts_keep_their_retail_controls(authored, retail):
    data, _, read = retail
    def selection(title, direction):
        return title.ljust(23, '\u3000') + f'Выбор{direction}　ПодтвердитьIM00　НазадIM01'

    # The song list and the Extra character selector use the same footer setter,
    # but neither uses the three-button selection template.
    prompts = {
        0x92e5e0: (selection('Выберите песню', 'IM06'), (0x2c8928,)),
        0x92e648: ('ПесняIM06　СтраницаIM03　УровеньIM02　ВыбратьIM00　НазадIM01', (0x2caa08,)),
        0x92e770: (selection('Применить ко всем', 'IM06'), (0x2cc2b4, 0x2cc428)),
        0x92e7b8: (selection('Выберите множитель', 'IM05'), (0x2cc4a0,)),
        0x93bcf8: ('Выберите рейватейль', (0x2d4da4, 0x2d4ef4)),
    }
    rows, _ = compiled_rows(authored, data, prompts.keys())
    pairs = ui.font_pairs(data)
    for off, (expected, calls) in prompts.items():
        original, translated = rows[off]
        assert ui.tokens(original[:-1].decode('cp932')) == ui.tokens(expected)
        assert translated == ui.lower(expected, pairs)
        for pc in calls:
            assert_source_pointer(retail, off, len(original), pc - 4, pc + 4, same_destination=True)
            assert read(pc, '<I') == (0x0c000000 | (0x2c5554 >> 2),)
            assert read(pc + 4, '<I')[0] >> 16 == 0x24a5  # A1 in the delay slot


def test_popup_sources_and_procurement_offers(authored, retail):
    data, _, read = retail
    # The equipment questions go through mode 7. The song menu passes a
    # separate copy of the same question straight to the confirmation popup.
    calls = {
        0x92df98: [(0x2c51cc, 0x2c51e8, 0x13f3c0)],
        0x92e800: [(0x2cc5a4, 0x2cc5bc, 0x13f3c0)],
        0x93d380: [(0x2dabc4, 0x2dabdc, 0x13f3c0)],
        0x93fc08: [(0x2e3840, 0x2e3858, 0x13f3c0)],
        0x940560: [(0x2ecb8c, 0x2ecba4, 0x13f3c0), (0x2ed3f4, 0x2ed40c, 0x13f3c0)],
        0x940590: [(0x2edef0, 0x2edf08, 0x13f3c0)],
        0x942680: [(0x30ef70, 0x30ef7c, 0x13cc38), (0x30f4e0, 0x30f4ec, 0x13cc38)],
        0x942788: [(0x30ff14, 0x30ff38, 0x13cc38)],
        0x9427f0: [(0x30ff2c, 0x30ff38, 0x13cc38)],
        0x942958: [(0x312074, 0x31208c, 0x13f3e4)],
    }
    rows, _ = compiled_rows(authored, data, calls.keys())
    for off, sites in calls.items():
        for lower, pc, consumer in sites:
            assert_source_pointer(retail, off, len(rows[off][0]), lower - 4, lower, same_destination=True)
            assert read(pc, '<I') == (0x0c000000 | (consumer >> 2),)
    assert rows[0x942788] == rows[0x942958]

    offers = [0x93d538, 0x93d590, 0x93d5e0, 0x93d630]
    assert read(0x896f28, '<4I') == tuple(off + 0xff000 for off in offers)
    targets = {key(off): authored['targets'][key(off)] for off in offers}
    catalog = campaign.ui_catalog(data, {**authored, 'targets': targets})
    _, report = ui.compile_package(data, catalog)
    assert report['procurement_templates'] == 4 and report['deferred_templates'] == 0
    for off, record in zip(offers, catalog['records'], strict=True):
        assert ui.tokens(record['ru']) == ['%s', 'CR']
        with pytest.raises(ValueError, match='unbound UI printf template slots'):
            ui.template_slots(off, ['CR'])


def test_campaign_item_use_operands_and_salon_prices(authored, retail):
    data, _, read = retail
    fmt = 0x92e128
    uses = {0x92e158, 0x92e168, 0x92e178, 0x97a4c0, 0x97a4c8, 0x97a4d0}
    prices = {0x93ee00, 0x93efd0, 0x93f1c8, 0x93f3d0}
    assert read(0x890f04, '<I') == (fmt + 0xff000,)
    assert read(0x2c5a9c, '<I') == (0x0c000000 | (0x3d6918 >> 2),)
    assert read(0x896e4a, '<2H') == (119, 191)
    for operands in (uses, uses - {0x92e158}, set()):
        targets = {key(i): authored['targets'][key(i)] for i in operands | prices | {fmt}}
        catalog = campaign.ui_catalog(data, {**authored, 'targets': targets})
        _, report = ui.compile_package(data, catalog)
        assert report['direct_candidates'] == len(operands)
        assert report['salon_price_templates'] == 4
        assert report.get('item_category_templates', 0) == int(operands == uses)
        assert report['deferred_templates'] == int(operands != uses)


def test_learned_skill_list_keeps_slots_and_newlines(authored, retail):
    data, _, read = retail
    expected = {
        0x941860: ('«%s»CR', 0x3089c0),
        0x941870: ('%s«%s»CR', 0x3089f4),
        0x941880: ('%s — новые навыкиCR%s', 0x308a34),
    }
    targets = {key(off): authored['targets'][key(off)] for off in expected}
    catalog = campaign.ui_catalog(data, {**authored, 'targets': targets})
    _, report = ui.compile_package(data, catalog)
    assert report['learned_skill_templates'] == 3 and report['deferred_templates'] == 0
    for row in catalog['records']:
        off = int(row['offset_hex'], 16)
        translated, pc = expected[off]
        assert row['ru'] == translated
        assert read(pc, '<I') == (0x0c000000 | (0x3d6918 >> 2),)
        with pytest.raises(ValueError, match='unbound UI printf template slots'):
            ui.template_slots(off, ui.tokens(translated.replace('%s', '', 1)))


def test_rest_message_uses_the_embedded_dialogue_source(authored, retail):
    data, image, read = retail
    offset = 0x93a438
    original = '『ＨＰ、ＭＰが全快した！』'
    source = image.address(offset, len(original.encode('cp932')) + 1)
    # The message operand belongs to this retail rest script. An identical
    # spelling elsewhere in the image would be a different dialogue source.
    assert read(0x8949d0, '<3I') == (0x0001ffff, source, 0x7ffff02b)
    expected = {offset: (original, '«HP и MP полностью восстановлены!»')}
    compiled_rows(authored, data, expected)


def test_recorded_items_have_complete_source_bound_russian_bodies(authored):
    # 00:28 / 00:29: these Japanese bodies were visible despite the matching
    # target rows being present. Keep the exact source and compact, complete
    # meaning; the runtime flow test separately exercises their admission.
    expected = {
        # The portrait identifies who named the item, not the item itself.
        0x84e460: ('命名', 'Автор'),
        0x84e7b8: ('命名：', 'Автор:'),
        0x8c52d8: (
            '真っ赤な色をした石。綺麗に見えるけど、使い方によっては爆弾になってしまうのだから恐ろしい。',
            'Ярко-красный камень. Красивый, но из него можно сделать бомбу. Страшновато.'),
        0x8c5f98: (
            'シュレリア様からの借り物。中にパージャの立体図面が記録されてる。',
            'Госпожа Шурелия дала брошь на время. Внутри хранится объёмная схема «Парджи».'),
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


def test_skill_editorial_groups_are_short_and_mechanics_read_naturally(authored, skill_offsets):
    rows = authored['targets']
    for off in skill_offsets:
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


def test_costume_names_reach_status_and_equipment_from_the_same_table(authored, retail):
    data, image, read = retail
    # Status stores the name directly at Type-15 widget +24. The equipment
    # list and preview use the same selector and first-word name getter.
    for pc, store, field in ((0x319c6c, 0x319c80, 120), (0x31c860, 0x31c870, 4),
                             (0x2d577c, 0x2d578c, 4), (0x2d590c, 0x2d591c, 120),
                             (0x18a2a0, 0x18a2b0, 0)):
        assert read(pc, '<I') == (0x0c000000 | (0x1888b8 // 4),)
        assert read(pc + 8, '<2I') == (0x0c000000 | (0x1888e0 // 4), 0x0040202d)
        assert read(store, '<I') == (0xae020000 | field,)  # sw v0, field(s0)
    assert read(0x1888e8, '<I') == (0x8c820000,)  # lw v0, 0(a0)
    assert read(0x1888b8, '<6I') == (0x2c8f001f, 0x11e00006, 0x240f0024,
                                    0x008f7818, 0x3c0e0071, 0x25ceec28)
    offsets = [image.offset(read(0x70ec28 + i * 36, '<I')[0], 1) for i in range(31)]
    assert len(set(offsets)) == 28  # Four records share the default costume.
    assert {key(off) for off in offsets} <= authored['targets'].keys()
    rows, report = compiled_rows(authored, data, set(offsets))
    assert report['direct_candidates'] == len(rows)
    assert rows[offsets[9]] == ('マルローネ'.encode('cp932') + b'\0',
                                ui.lower('Марлоне', ui.font_pairs(data)))
    assert all(source != target for source, target in rows.values())


def test_pr56_equipment_formation_and_enemy_text_has_explicit_retail_rows(authored, retail):
    data, image, read = retail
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
        assert addr == image.address(off, 1)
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
        assert read(field, '<I') == (image.address(off, 7),)
        expected[off] = 'にょ？', 'Нё?'
    compiled_rows(authored, data, expected)


def test_cards_and_equipment_labels_keep_their_retail_source_identity(authored, retail):
    data, image, read = retail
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
        0x960e90: ('詠唱を止める', 'Прервать пение', [(0x31c128, 0x31c12c)]),
        0x940188: ('売却価格', 'Цена', [(0x2e6874, 0x2e6878)]),
        0x960eb0: ('始めは歌わない', 'Не петь в начале', [(0x31c54c, 0x31c550)]),
        0x960f08: ('グラスノ結晶', 'Кристалл грасно', [(0x31f530, 0x31f534)]),
        0x960f28: ('新しいアイテム', 'Новый предмет', [(0x31fe48, 0x31fe4c)]),
        0x960f38: ('古いアイテム', 'Прежний предмет', [(0x31fe50, 0x31fe54)]),
    }
    rows, report = compiled_rows(authored, data, expected)
    assert report['direct_candidates'] == len(expected)
    for off, (source, _) in rows.items():
        for hi_pc, lo_pc in expected[off][2]:
            assert_source_pointer(retail, off, len(source), hi_pc, lo_pc)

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
        (0x31c448, 0x142ca8), (0x31c61c, 0x142ca8), (0x2e6c78, 0x142ca8),
        (0x142400, 0x11e274), (0x1425f4, 0x1163b0),
        (0x31f6f4, 0x119060), (0x31ff24, 0x1163b0),
        (0x119074, 0x1163b0), (0x1163ec, 0x116588), (0x117638, 0x13233c),
    ):
        assert read(site, '<I') == (0x0c000000 | (callee >> 2),)


def test_battle_skill_description_and_hp_label_source_rows(authored, retail, skill_offsets):
    expected = {
        0x8a3600: ('高速で剣を振り下ろし、衝撃波で対象に物理＋風属性の中ダメージ。',
                   'Резкий удар мечом сверху. Ударная волна: средний физический урон и урон ветром.'),
        0x84e7a8: ('消費ＨＰ', 'Расход HP'),
        0x9622c0: ('自動発動スキル', 'Автонавык'),
        0x9622d0: ('回復スキル', 'Лечение'),
        0x9622e0: ('消費ＨＰ', 'Цена HP'),
    }
    data, image, read = retail
    compiled_rows(authored, data, expected)
    for offset, (_, translated) in expected.items():
        assert authored['targets'][key(offset)]['parts'] == [translated]
    # Three branches of the Skill-card constructor replace the descriptor's
    # source pointer before the list draw; the HP value lives in the next row.
    label_slot = 0x435f90 + 11 * 48 + 24
    assert read(label_slot, '<I') == (image.address(0x84e7a8, 1),)
    for off, pc, store in ((0x9622c0, 0x32a12c, 0x32a138),
                           (0x9622d0, 0x32a13c, 0x32a148),
                           (0x9622e0, 0x32a164, 0x32a16c)):
        high, low = read(pc, '<2I')
        assert high >> 16 == 0x3c0f and low >> 16 == 0x25ef
        immediate, = struct.unpack('<h', struct.pack('<H', low & 0xffff))
        assert ((high & 0xffff) << 16) + immediate == image.address(off, 1)
        assert read(store, '<I') == ({0x32a138: 0xadcf0228, 0x32a148: 0xadcf61b8,
                                      0x32a16c: 0xae0f0228}[store],)
    assert read(0x32a174, '<I') == (0x0c061042,)  # read cost, not a text renderer
    assert read(0x32a190, '<2I') == (0x0c046418, 0x24a55f90)  # draw template 0x435f90
    assert read(0x119074, '<I') == (0x0c0458ec,)  # shared descriptor list
    # The body uses a different descriptor in the same draw list. Its
    # initializer sets 9 columns and a 6 px gap, independently of the text.
    assert read(0x1cf51c, '<I') == (0x0c0ca804,)
    assert read(0x32a090, '<I') == (0x0c060f8f,) and read(0x183e40, '<I') == (0x8c820014,)
    # The five sets of nine slots share an empty placeholder. Only the 35
    # populated +20 pointers belong to the description profile; never +0/+4.
    descriptions = []
    for index in range(264, 309):
        title, alternate, body = read(0x6e64a0 + index * 24, '<II12xI')
        if data[body - 0xff000]:
            assert body not in (title, alternate)
            descriptions.append(body - 0xff000)
    assert descriptions == skill_offsets
    assert read(0x32a098, '<I') == (0xae020198,)
    assert read(0x329fc0, '<3I') == (0x3c0e0043, 0x240f0609, 0xadcf6120)
    assert read(0x436110 + 4, '<2h') == (13, 83)
    for off in skill_offsets:
        row=authored['targets'][key(off)]
        end=data.index(b'\0',off,off+4096)
        assert row['source_sha256']==hashlib.sha256(data[off:end+1]).hexdigest()


def test_skill_semantic_groups(authored, retail, tmp_path, skill_offsets):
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
    rows, _ = compiled_rows(authored, data, skill_offsets)
    for off, (_, target) in rows.items():
        assert target.count(ui.JOIN_SPACE_PAIR) == sum(
            part.count('\u00a0') for part in authored['targets'][key(off)]['parts'])
    assert '\u00a0' not in authored['targets'][key(0x8a35f0)]['parts'][0]
    assert len(authored['targets'][key(0x8a3b30)]['parts']) == 2  # preserve stock CR/control partition

    # Measure the entire actual default-face corpus using the production
    # planner and integer per-glyph FreeType estimates. No screenshots or
    # hand-picked fake widths stand in for the installed catalogue.
    from native_fixture_build import NativeProgram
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
    inputs = [str(len(rows))]
    for off, (_, raw) in rows.items():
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
    binary = NativeProgram(('tests/ui/skill_readability_cpu.cpp',), flags=('-O2',),
                           compiler='g++', timeout=90).build(tmp_path / 'skill-readability')
    result = subprocess.run([binary], input=' '.join(inputs), capture_output=True, text=True, timeout=20)
    assert result.returncode == 0, result.stdout + result.stderr
    measured = re.findall(r'^([0-9a-f]+) cell16=\d+ rows=[1-4] relaxed=\d+$', result.stdout, re.M)
    assert [int(identifier, 16) for identifier in measured] == list(rows)


def test_retail_producers_and_package_keep_exact_sources_and_back_icon(authored, retail):
    expected = {off: (original, GUIDE + 'IM01' if off == 0x92e280 else parts[0])
                for off, (original, parts) in VISIBLE.items()}
    rows, _ = compiled_rows(authored, retail[0], expected)
    for off, (source, _) in rows.items():
        assert_source_pointer(retail, off, len(source), *PRODUCERS[off], same_destination=True)
    target = rows[0x92e280][1]
    assert target.endswith(ui.lower('Назад', ui.font_pairs(retail[0]))[:-1] + b'IM01\0')
    assert target.count(b'IM01') == 1


def test_element_labels_leave_room_for_three_digit_values(authored, retail):
    ImageFont = pytest.importorskip('PIL.ImageFont')
    _, image, read = retail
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

    source_map = {image.address(off, 1): off for off in STATS}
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


def test_field_interaction_message_catalog_has_every_retail_reference(authored, retail):
    data, image, read = retail
    # The retail field interaction records share a contiguous static feedback
    # pool, independent of EVD dialog and NPC/shop tables. Derive coverage from
    # every descriptor pointer rather than pinning the one reported exit.
    start = image.address(0x911ac0, 1)
    end = image.address(0x912700, 1)
    by_source = {}
    for operand in range(0x7fbb00, 0x829520, 4):
        pointer, = read(operand, '<I')
        if start <= pointer <= end and not pointer % 8:
            by_source.setdefault(pointer - start + 0x911ac0, []).append(operand)
    assert len(by_source) == 72
    assert sum(map(len, by_source.values())) == 186
    assert len(by_source[0x912230]) == 8  # shared restriction from issue #498
    rows, _ = compiled_rows(authored, data, by_source.keys())
    for source, target in rows.values():
        assert source != target
        assert ui.tokens(source[:-1].decode('cp932')) == ui.tokens(target[:-1].decode('cp932'))
    assert rows[0x912230][1] == ui.lower('Сейчас не время идти туда!', ui.font_pairs(data))


def test_song_table_nonempty_battle_descriptions_have_authored_targets(authored, retail):
    data, image, read = retail
    # The original song accessors read each 0x90-byte record; the selected
    # detail and bonus come from different pointers. Empty unused records
    # are not translated just to satisfy a raw record-count assertion.
    assert read(0x187e44, '<2I') == (0x03e00008, 0x8c820084)
    assert read(0x187e54, '<2I') == (0x03e00008, 0x8c82008c)
    members = set()
    descriptions = 0
    for index in range(105):
        base = 0x70b118 + index * 0x90
        for field in (0x84, 0x88, 0x8c):
            pointer, = read(base + field, '<I')
            offset = pointer - 0xff000
            if not data[offset]:
                continue
            assert image.address(offset, 1) == pointer
            members.add(offset)
            if field == 0x84:
                descriptions += 1
    assert descriptions == 78 and 0x8bade8 in members
    rows, _ = compiled_rows(authored, data, members)
    # The compact panel uses the same «Пение:» timing prefix as the other
    # elemental rows. Require both the resistance and all-element attack.
    assert rows[0x8bd238][1] == ui.lower(
        'Пение: защита от стихий и атаки всеми стихиями.',
        ui.font_pairs(data))


def test_inventory_receipt_template_is_a_distinct_authenticated_owner(authored, retail):
    data, image, read = retail
    off = 0x92e0b0
    assert read(0x2c52cc, '<7I') == (
        0x0c0b6079, 0x85e47304, 0x0040302d, 0x03a0202d,
        0x3c0500a3, 0x0c0f5a46, 0x24a5d0b0)
    assert read(0x2c5324, '<8I') == (
        0x03a0202d, 0x24050006, 0x2406ffff, 0x2407ffff,
        0x24080032, 0x2409ffff, 0x0c04fcf0, 0x240a0001)
    selected = {**authored, 'targets': {key(off): authored['targets'][key(off)]}}
    payload, report = ui.compile_package(data, campaign.ui_catalog(data, selected))
    assert report['inventory_receipt_templates'] == 1 and report['direct_candidates'] == 0
    row, ns, nt, flags = ui.ROW.unpack_from(payload, 44)
    assert row == off and flags == 1
    assert payload[60:60+ns] == data[off:off+ns]
    assert payload[60+ns:] == ui.lower('Получен предмет: «%s».', ui.font_pairs(data))
    with pytest.raises(ValueError, match='unbound UI printf template slots'):
        ui.template_slots(off, [])


def test_field_literals_and_reward_slots(authored, retail):
    data, _, read = retail
    # The JP pickup says コール, but the next call credits the ordinary Leaf wallet.
    assert read(0x19bf0c, '<I') == (0x0c000000 | (0x2bfcfc >> 2),)
    assert authored['targets'][key(0x90c260)]['parts'] == ['Получено лифов: ', '.']
    # Direct operands of the field message wrappers. Same-spelling sources
    # at different addresses need independent bindings.
    # Six messages go in register 9, two go through the A0 wrapper.
    # In both cases the ADDIU completing the pointer is in the JAL delay slot.
    literals = {
        0x90c2e8: (0x19cd88, 0x19cd90), 0x90c308: (0x19cf1c, 0x19cf24),
        0x90c328: (0x19cf40, 0x19cf48), 0x9115f8: (0x1c0450, 0x1c05c0),
        0x911608: (0x1c04c0, 0x1c04c8), 0x924498: (0x1cbbe0, 0x1cbbe8),
        0x940628: (0x2f04a0, 0x2f0668), 0x940638: (0x2f050c, 0x2f0514),
    }
    rows, _ = compiled_rows(authored, data, literals.keys())
    for off, (upper, lower) in literals.items():
        assert_source_pointer(retail, off, len(rows[off][0]), upper, lower, same_destination=True)
        register = read(upper, '<I')[0] >> 16 & 31
        consumer = {9: 0x19b14c, 4: 0x19b11c}[register]
        assert read(lower - 4, '<I') == (0x0c000000 | (consumer >> 2),)
    formats = {0x90c260: ['%d'], 0x90c278: ['%s'], 0x90c2b0: ['%s', '%s'],
               0x90c2d0: ['%s'], 0x9115d8: ['%s', '%s'], 0x92e0b0: ['%s'],
               0x93d700: ['%s']}
    for off, slots in formats.items():
        source = data[off:data.index(0, off)].decode('cp932')
        assert ui.tokens(source) == slots
        assert ui.template_slots(off, slots) == len(authored['targets'][key(off)]['parts']) - 1
    for off, bad in [(0x90c260, ['%s']), (0x90c2d0, ['%d']), (0x9115d8, ['%s']),
                     (0x90c260, ['%d', '%d'])]:
        with pytest.raises(ValueError):
            ui.template_slots(off, bad)
