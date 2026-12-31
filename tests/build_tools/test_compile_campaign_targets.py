"""Source-only admission and preservation of the original text segment layout."""
import json
import os
import subprocess
import hashlib
from pathlib import Path
import struct
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import compile_campaign_targets as kit
import compile_native_text_overlay as story
import compile_native_ui_text as ui
import program_image

STORY_ID = 'Event/2.evd:dialogue/5'
UI_ID = 'SLPS_256.04:ui/cstr/0090c2b0'
HASH = 'a' * 64


def targets():
    return ({'format': kit.STORY_FORMAT, 'binding': dict(story.BINDING),
             'targets': {STORY_ID: {'source_sha256': HASH, 'parts': {'2': 'Новый текст'}}}},
            {'format': kit.UI_FORMAT, 'elf_sha256': story.BINDING['elf_sha256'],
             'targets': {UI_ID: {'source_sha256': HASH, 'parts': ['', ' — ', '']}}})


ROOT = Path(__file__).resolve().parents[2]
COMPILER = ROOT / 'tools/compile_campaign_targets.py'


def compile_campaign(installed, authored, mode, output):
    return subprocess.run([sys.executable, str(COMPILER), '--installed-game-data', str(installed),
                           '--targets', str(authored), mode, str(output)],
                          capture_output=True, text=True, timeout=900)


def test_compile_rejects_invalid_targets_before_reading_game_data(tmp_path):
    story_doc, ui_doc = targets()
    ui_doc['targets'][UI_ID]['parts'][0] = '%s'
    for name, document in [('story', story_doc), ('ui', ui_doc)]:
        (tmp_path / f'{name}.targets.json').write_text(json.dumps(document))
    result = compile_campaign(tmp_path / 'missing', tmp_path, '--out', tmp_path)
    assert result.returncode == 2 and 'duplicate source controls' in result.stderr
    assert not list(tmp_path.glob('*.at1*'))


def test_compile_reports_incomplete_install_without_publishing(tmp_path):
    installed = tmp_path / 'game-data'
    elf = (ROOT / 'game-data/boot.elf').read_bytes()
    for relative, payload in program_image.split(elf).items():
        path = installed / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(payload)
    assert program_image.read_directory(installed) == elf
    if sys.platform == 'linux':
        assert kit.resources.read_installed_elf(installed) == elf
    result = compile_campaign(installed, ROOT / 'localization/ru-campaign', '--out', tmp_path)
    assert result.returncode == 2, result.stderr
    assert 'Traceback' not in result.stderr
    assert not list(tmp_path.glob('*.at1*'))


def test_campaign_diary_clue_and_ayatane_recollection():
    targets = json.loads((ROOT / 'localization/ru-campaign/story.targets.json').read_bytes())['targets']

    def dialogue(event, row):
        parts = targets[f'Event/{event}.evd:dialogue/{row}']['parts']
        return [parts[key] for key in sorted(parts, key=int)]

    # Read down the first column of the entry named in the chest clue.
    date = targets['Event/464.evd:choice/7/0']['parts']['0']
    assert date in dialogue(466, 5)[0]
    initials = ''.join(line[0] for row in range(1, 5) for line in dialogue(464, row))
    assert initials.upper() == 'НАЖМИНАШКАФ'

    # Lyner quotes Ayatane's three lines verbatim, not a second paraphrase.
    for i in range(3):
        assert dialogue(407, 13 + i) == dialogue(492, 26 + i)


def test_installed_campaign_build_verify_and_reject_stale_package(tmp_path):
    installed = os.getenv('AT1_INSTALLED_GAME_DATA')
    if not installed:
        pytest.skip('set AT1_INSTALLED_GAME_DATA to a complete PLAYER game-data directory')
    authored = ROOT / 'localization/ru-campaign'
    built = compile_campaign(installed, authored, '--out', tmp_path)
    assert built.returncode == 0, built.stderr
    receipt = json.loads(built.stdout)
    story_file, ui_file = tmp_path / 'story.at1ru', tmp_path / 'ui.at1ui'
    assert receipt['story_sha256'] == hashlib.sha256(story_file.read_bytes()).hexdigest()
    assert receipt['story_sha256'] == '1ad39cb7f55ae77418b48e8a0cbf3919d371d260fa05fb9ee0e089b7f21542e3'
    assert receipt['ui_rows'] > 0 and receipt['story_records'] > 0
    assert receipt['ui_sha256'] == hashlib.sha256(ui_file.read_bytes()).hexdigest()
    verified = compile_campaign(installed, authored, '--check', tmp_path)
    assert verified.returncode == 0, verified.stderr
    assert json.loads(verified.stdout) == receipt
    ui_file.write_bytes(b'stale translation')
    rejected = compile_campaign(installed, authored, '--check', tmp_path)
    assert rejected.returncode == 2 and 'stale campaign package' in rejected.stderr
    assert ui_file.read_bytes() == b'stale translation'


def literal(source, parts):
    raw = source.encode('cp932') + b'\0'
    return raw, {'candidates': [{'source_sha256': hashlib.sha256(raw).hexdigest(),
                                'source_size': len(raw)}], 'parts': parts}


def test_sparse_edits_preserve_bound_retail_glyphs_and_canonicalize_new_text():
    elf = (ROOT / 'game-data/boot.elf').read_bytes()
    base = (ROOT / 'localization/ru-opening/basic-ui.at1ui').read_bytes()
    # Both glyphs decode to an ellipsis for the reader, but the game and
    # the translation have separate glyph owners and measurements.
    original, western = bytes.fromhex('8163'), bytes.fromhex('f0a0')
    assert original in ui.font_pairs(elf)
    off, ns, nt, flags = ui.ROW.unpack_from(base, 44)
    assert not flags
    end = 44 + ui.ROW.size + ns + nt
    other, _, _, flags = ui.ROW.unpack_from(base, end)
    assert not flags
    key = f'SLPS_256.04:ui/cstr/{off:08x}'
    other_key = f'SLPS_256.04:ui/cstr/{other:08x}'
    start = end - nt

    def replace(payload):
        return (base[:44] + ui.ROW.pack(off, ns, len(payload)+1, 0)
                + base[44+ui.ROW.size:start] + payload + b'\0' + base[end:])

    def edit(wire, targets):
        return ui.edit_package(elf, wire, {'base_sha256': kit.sha(wire), 'targets': targets})

    inherited = replace(original + western)
    assert edit(inherited, {})[0] == inherited
    changed, report = edit(inherited, {other_key: 'Надпись'})
    assert report['changed_ids'] == [other_key]
    assert changed[:start+5] == inherited[:start+5]
    assert edit(inherited, {key: '……'})[0] == replace(western * 2)
    missing = 'π'.encode('cp932')
    assert missing not in ui.font_pairs(elf)
    for bad in (b'CR', b'X', b'\x81', b'\xf0\xa3', missing, original + ui.JOIN_SPACE_PAIR + ui.VIRTUAL_ASCII[' ']):
        with pytest.raises(ValueError, match=key):
            edit(replace(bad), {other_key: 'Надпись'})


def test_observed_literals_compile_only_under_pinned_elf_identity(monkeypatch):
    raw, target = literal('装備選択IM06　決定IM00　戻るIM01',
                          ['Снаряжение', '　ОК', '　Назад', ''])
    # Invented ELF32 with a mapped executable and read-only data section;
    # both contain the same literal. Only the latter is a source candidate.
    data = bytearray(1024)
    data[:7] = b'\x7fELF\x01\x01\x01'
    struct.pack_into('<HHI', data, 16, 2, 8, 1)
    struct.pack_into('<H', data, 40, 52)
    struct.pack_into('<I', data, 28, 52)  # program header offset
    struct.pack_into('<I', data, 32, 128)  # section header offset
    struct.pack_into('<4H', data, 42, 32, 1, 40, 3)
    struct.pack_into('<8I', data, 52, 1, 0, 0x100000, 0, len(data), len(data), 7, 4)
    struct.pack_into('<10I', data, 168, 0, 1, 6, 0x100140, 320, 128, 0, 0, 4, 0)
    struct.pack_into('<10I', data, 208, 0, 1, 2, 0x100200, 512, 512, 0, 0, 4, 0)
    data[320:320+len(raw)] = raw
    data[512:512+len(raw)] = raw
    stock = '武器'.encode('cp932') + b'\0'
    data[608:608+len(stock)] = stock
    data = bytes(data)
    pinned = kit.sha(data)
    monkeypatch.setitem(story.BINDING, 'elf_sha256', pinned)
    assert list(kit.static_string_sections(data)) == [(512, 1024)]
    authored = {'format': kit.UI_FORMAT, 'elf_sha256': pinned,
                'targets': {'SLPS_256.04:ui/cstr/00000260':
                            {'source_sha256': kit.sha(stock), 'parts': ['Оружие']}},
                'observed_literals': {'equipment.choose_item': target}}
    report = []
    catalog = kit.ui_catalog(data, authored, observed_report=report)
    assert kit.ui_catalog(data, authored) == catalog  # diagnostics must not change the package
    assert report[0]['status'] == 'bound' and report[0]['offset'] == '00000200'
    assert len(catalog['records']) == 2
    discovered = catalog['records'][1]
    assert discovered['source_hex'] == raw.hex()
    assert ui.tokens(discovered['ru']) == ['IM06', 'IM00', 'IM01']
    # Synthetic face: only the original shared spaces needed by this fixture.
    monkeypatch.setattr(ui, 'font_pairs', lambda _: {b'\x81\x40'})
    package, summary = ui.compile_package(data, catalog)
    assert summary['count'] == 2 and package.startswith(ui.MAGIC + bytes.fromhex(pinned))
    # A sparse edit also authenticates the unchanged rows, even when the
    # caller supplies a matching digest for a damaged base package.
    edits = {'base_sha256': kit.sha(package), 'targets': {'SLPS_256.04:ui/cstr/00000260': 'Меч'}}
    changed, edit_report = ui.edit_package(data, package, edits)
    assert changed != package and edit_report['changed_ids'] == list(edits['targets'])
    at = package.rindex(b'IM06')
    for replacement in (b'IM00', b'ZZ06', ui.VIRTUAL_ASCII['I'] + ui.VIRTUAL_ASCII['M']):
        damaged = package[:at] + replacement + package[at+4:]
        with pytest.raises(ValueError, match='00000200: protected native controls'):
            ui.edit_package(data, damaged, {**edits, 'base_sha256': kit.sha(damaged)})
    with pytest.raises(ValueError, match='record must be an object'):
        ui.compile_package(data, {**catalog, 'records': [None]})
    with pytest.raises(ValueError, match='retail ELF binding drift'):
        kit.ui_catalog(data[:-1] + b'\xff', authored, observed_report=[])
    # A stripped section table or a data section outside PT_LOAD must leave
    # explicit rows intact instead of breaking a previously valid build.
    for kind in ('stripped', 'unmapped'):
        unavailable = bytearray(data)
        if kind == 'stripped':
            struct.pack_into('<I', unavailable, 32, 0)
        else:
            struct.pack_into('<I', unavailable, 208+12, 0x200000)
        unavailable = bytes(unavailable)
        unavailable_hash = kit.sha(unavailable)
        monkeypatch.setitem(story.BINDING, 'elf_sha256', unavailable_hash)
        authored['elf_sha256'] = unavailable_hash
        refused = []
        catalog = kit.ui_catalog(unavailable, authored, observed_report=refused)
        assert len(catalog['records']) == 1 and refused[0]['status'] == 'unavailable'
        _, summary = ui.compile_package(unavailable, catalog)
        assert summary['count'] == 1
