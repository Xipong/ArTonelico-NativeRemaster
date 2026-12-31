"""Installed image boundaries and upgrade safety, independent of ISO tooling."""
import hashlib
from pathlib import Path
import struct
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import at1_iso_root as source
import program_image as image


def test_v1_bank_bytes_and_flat_fixtures():
    # Independent reference from the original AT1MEM01 writer, no disc required.
    elf = (bytes(range(256)) * 39_000)[:9_974_324]
    parts = image.split(elf)
    memory = parts[image.MEMORY]
    count, = struct.unpack_from('<I', memory, 12)
    assert hashlib.sha256(memory[:16 + count * 12]).hexdigest() == (
        '791a1ecc7cc7ae882bea51542de7462d2065f94bb3ee9f344db79ea888b7a526')
    assert hashlib.sha256(b''.join(parts[path] for path in image.PATHS)).hexdigest() == (
        '73a38963709d51e948a991b5086c209b1f25fd9aac8a9d5435f90961a2614e0e')
    assert image.restore(lambda name, limit: parts[name]) == elf
    flat = image.split(b'fixture')
    assert flat == {image.MEMORY: struct.pack('<8sII', b'AT1MEM01', 7, 0) + b'fixture'}
    assert image.restore(lambda name, limit: flat[name]) == b'fixture'


def test_exact_retail_banks_and_recovery():
    path = ROOT / 'game-data/boot.elf'
    if not path.is_file():
        pytest.skip('original retail compiler input not supplied')
    elf = path.read_bytes()
    parts = image.split(elf)
    assert set(parts) == set(image.PATHS) and 'boot.elf' not in parts
    assert parts[image.MEMORY].startswith(b'AT1MEM01')
    assert parts['database/crystals.at1db'] == elf[0x6066c8:0x60c118]
    assert parts['database/recipes.at1db'] == elf[0x613fa0:0x6149d8]
    assert parts['database/recipes.at1db'][-24:-22] == b'\xff\xff'
    assert len(parts['database/enemies.at1db']) == 171 * 64
    assert len(parts['database/skills.at1db']) == 309 * 24
    assert len(parts['database/songs.at1db']) == 105 * 144
    assert len(parts['fonts/retail.at1font']) == 2279 * (2+288)
    assert hashlib.sha256(parts['system/resources.at1index']).hexdigest() == (
        '75691f7ee14a3fe1ab308648c06c85c411ecb7177fa795d5d4226e679e5151b8')
    assert image.restore(lambda name, limit: parts[name]) == elf
    # Resolve each source pointer through the on-disk v1 map. A substring
    # search misses misplaced duplicate labels and cannot see the costume
    # records kept in the memory complement between two string pools.
    import json
    targets = json.loads((ROOT / 'localization/ru-campaign/ui.targets.json').read_bytes())['targets']
    memory = parts[image.MEMORY]
    count, = struct.unpack_from('<I', memory, 12)
    header = 16 + count * 12
    assert hashlib.sha256(memory[:header]).hexdigest() == (
        '791a1ecc7cc7ae882bea51542de7462d2065f94bb3ee9f344db79ea888b7a526')
    strings = 'localization/ja/ui.at1strings'
    spans = []
    cursor = {image.MEMORY: header, strings: 0}
    previous = 0
    for bank, offset, length in struct.iter_unpack('<III', memory[16:header]):
        spans.append((previous, offset, image.MEMORY, cursor[image.MEMORY]))
        cursor[image.MEMORY] += offset - previous
        if image.PATHS[bank] == strings:
            spans.append((offset, offset + length, strings, cursor[strings]))
            cursor[strings] += length
        previous = offset + length
    for key, target in targets.items():
        start = int(key.rsplit('/', 1)[1], 16)
        end = elf.index(0, start) + 1
        match = [(name, base + start - lo) for lo, hi, name, base in spans if lo <= start and end <= hi]
        assert len(match) == 1, key
        name, at = match[0]
        if name == image.MEMORY:
            assert 0x8bd6a8 <= start < end <= 0x8bee70, key
        actual = parts[name][at:at + end - start]
        assert actual == elf[start:end], key
        assert hashlib.sha256(actual).hexdigest() == target['source_sha256'], key


def test_reject_alternate_partition_and_bad_lengths():
    parts = image.split(bytes(9_974_324))
    def restore():
        return image.restore(lambda name, limit: parts[name])
    memory = parts[image.MEMORY]
    for bad in (b'', memory[:-1], memory+b'!', memory[:12]+struct.pack('<I', 0xffffffff)+memory[16:],
                memory[:16]+bytes(12)+memory[28:], struct.pack('<8sII', b'AT1MEM01', 9_974_324, 0)+bytes(9_974_324)):
        parts[image.MEMORY] = bad
        with pytest.raises(ValueError):
            restore()
    parts[image.MEMORY] = memory
    parts['database/items.at1db'] += b'!'
    with pytest.raises(ValueError):
        restore()


def test_migrate_authenticated_only_preserve_conflict_and_resume(tmp_path, monkeypatch):
    boot = tmp_path / 'boot.elf'
    elf = b'fixture' + bytes(9_974_324 - 7)
    monkeypatch.setattr(source, 'ELF_SHA256', hashlib.sha256(elf).hexdigest())
    monkeypatch.setattr(source, 'SOURCE_INDEX_SHA256', hashlib.sha256(b'index').hexdigest())
    (tmp_path / 'disc.at1layout').write_bytes(b'index')
    boot.write_bytes(b'wrong')
    with pytest.raises(ValueError):
        image.migrate(tmp_path)
    assert boot.read_bytes() == b'wrong'
    boot.write_bytes(elf)
    item = tmp_path/'database/items.at1db'
    item.parent.mkdir()
    item.write_bytes(b'custom')
    with pytest.raises(ValueError):
        image.migrate(tmp_path)
    assert boot.read_bytes() == elf and item.read_bytes() == b'custom'
    assert not (tmp_path/image.MEMORY).exists()
    item.write_bytes(image.split(elf)['database/items.at1db'])
    image.migrate(tmp_path)
    image.migrate(tmp_path)
    assert not boot.exists() and image.read_directory(tmp_path) == elf
    boot.write_bytes(elf)  # a leftover original cannot mask a broken bank
    item.write_bytes(b'!' + item.read_bytes()[1:])
    with pytest.raises(ValueError):
        image.read_directory(tmp_path)
