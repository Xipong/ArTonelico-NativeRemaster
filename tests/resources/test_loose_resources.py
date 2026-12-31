"""Bounded named TIM2 export and the real retail AOT consumer, without booting."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import json
import os
import shutil

import pytest

from resource_elf_fixture import fake_elf
from test_native_resource_manifest import package_fixture
from test_native_tim2_consumer import compile_consumer, run_consumer, ROOT
import export_loose_resources as loose
import program_image
from native_compilation_fixture import compile_until


def test_export_selection_and_source_binding(tmp_path, monkeypatch):
    blob, binding, members, pack, root, _, expected = package_fixture(tmp_path, 2)
    root = loose.ar.Entry(root.name, root.sector, root.size + loose.ar.SECTOR, 0x100)
    unknown = loose.ar.Entry('res/TIM/test/opaque.tim.lzr', 2, 16)
    pack += bytes(loose.ar.SECTOR)
    receipt, index, _ = loose.encode(17, root, 0x200, list(enumerate(members)), pack, loose.MAX_DECODED)
    # The released loose inventory includes the exact serialized index and receipt.
    assert loose.sha(index) == '8f0acbf1d7c52aaf88aa7ff357d97bdbd29bb89f53e2481f2ce758329b829a14'
    assert loose.sha(loose.json_bytes(receipt)) == 'ad0619fb50350bf14e7e032e5f2cfac108826c5e5c1bc55faf50637df3d1623f'
    assert receipt['assets'] == binding['assets']
    assert index[128:] == blob[128:128 + 2 * 224]
    monkeypatch.setattr(loose, 'ROOTS', {root.name: (loose.sha(pack), receipt['blob_sha256'])})
    elf = fake_elf([root])
    def validate_elf(data, profile):
        assert data == elf and profile is loose.PROFILE
        return loose.ar.ElfImage(data)
    monkeypatch.setattr(loose.rp, 'validate_elf', validate_elf)
    monkeypatch.setattr(loose.ar, 'read_retail_index', lambda *args: [root])
    table = [(17, root, 0, 0x200, [*members, unknown])]
    monkeypatch.setattr(loose.registry, 'fp_tables', lambda *args: table)
    installed = tmp_path/'game-data'
    for name, payload in program_image.split(elf).items():
        path = installed / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(payload)
    fp = installed/loose.PHYSICAL_PATH/root.name
    fp.parent.mkdir(parents=True)
    fp.write_bytes(pack)
    out = tmp_path/'fresh loose resources'
    result = loose.produce(installed, out)
    assert result['rpk_bytes_read'] == root.size
    assert result['whole_rpk_sha256_verified'] is False
    assert json.loads((out/'loose-resource-receipt.json').read_text()) == result
    assert (out/root.name/'index.at1res').read_bytes() == index
    for row, data in zip(receipt['assets'], expected):
        assert (out/root.name/row['logical']).read_bytes() == data
    assert not (out/root.name/unknown.name).exists()
    with pytest.raises(FileExistsError):
        loose.produce(installed, out)
    with fp.open('r+b') as stream:
        stream.seek(root.size - 1)
        stream.write(b'!')
    with pytest.raises(ValueError, match='original FP SHA-256'):
        loose.produce(installed, tmp_path/'bad')
    table[0][4].append(members[0])
    with pytest.raises(ValueError, match='ambiguous'):
        loose.produce(installed, tmp_path/'bad')
    assert not (tmp_path/'bad').exists()


def test_private_player_overlay_inventory(tmp_path):
    source = os.environ.get('AT1_COMPONENT_DATA')
    if not source:
        pytest.skip('supply private installed retail components')
    import package_port as port
    from export_loose_resources import produce
    data = Path(source)
    root = tmp_path / 'loose'
    produce(data, root)
    payload = port.Payload()
    payload.tree(root, port.LOOSE_PREFIX[:-1])
    assert port.loose_inventory(payload.inventory) == port.LOOSE_INVENTORY
    name = next(n for n in payload.inventory if n.endswith('.tm2'))
    payload.inventory[name]['sha256'] = '0' * 64
    with pytest.raises(ValueError, match='inventory mismatch'):
        port.loose_inventory(payload.inventory)


def test_private_loose_resources_actual_aot(tmp_path):
    source = os.environ.get('AT1_COMPONENT_DATA')
    raw = os.environ.get('AT1_RESOURCE_RAW_AOT')
    if not source or not raw:
        pytest.skip('private retail component data and raw AOT required')
        return
    source, raw = Path(source), Path(raw)
    elf = Path(os.environ.get('AT1_ELF', ROOT/'game-data/boot.elf'))
    stage = tmp_path/'PC install stage with spaces'
    assets = stage/'assets'
    assets.mkdir(parents=True)
    font = stage/'fonts.at1res'
    shutil.copyfile(source/'fonts.at1res', font)
    loose_dir = assets/'loose-resources'
    receipt = loose.produce(source, loose_dir)
    assert receipt['rpk_bytes_read'] == 702464
    assert receipt['payload_and_index_bytes'] == 1100896
    assert sum(row['package']['asset_count'] for row in receipt['roots']) == 29
    generated = tmp_path/'generated'
    compile_until(generated, 'resource', raw=raw, elf=elf)
    exe = compile_consumer(tmp_path, ROOT/'native', generated)

    # Stage an independent expected file for each case so editing the install
    # witness cannot change the expected bytes. Packed resources use the native decoder.
    def prepare_case(package, logical):
        fp = tmp_path/Path(package['root_name']).name
        data = (source/loose.PHYSICAL_PATH/package['root_name']).read_bytes()
        assert loose.sha(data) == package['pack_sha256']
        fp.write_bytes(data)
        installed = loose_dir/package['root_name']/logical
        expected = tmp_path/Path(logical).name
        presented = installed.read_bytes()
        assert loose.sha(presented) == next(row['sha256'] for row in package['assets'] if row['logical']==logical)
        expected.write_bytes(presented)
        return installed, (elf, font, fp, expected, package['root_name'], logical)

    battle, title = [row['package'] for row in receipt['roots']]
    member, args = prepare_case(battle, loose.BATTLE_ATLAS)
    assert loose.sha(args[3].read_bytes()) == loose.BATTLE_ATLAS_SHA256
    _, title_args = prepare_case(title, 'res/TIM/title/AT_LOGO1_3.tm2')
    def witness(mode, args, reads):
        result = run_consumer(exe, mode, *args)
        assert f'fp_reads={reads} size=33856 alloc/free=1/1' in result
        print(result.strip())
    witness('loose-unwind', args, 0)
    witness('loose', title_args, 0)
    data = member.read_bytes()
    member.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))  # same-size corruption
    witness('loose-fallback', args, 1)
    witness('loose', title_args, 0)  # other root still admitted
    member.write_bytes(data)
    index = loose_dir/battle['root_name']/'index.at1res'
    data = bytearray(index.read_bytes()); data[128 + 64] = ord('.')
    index.write_bytes(data)
    witness('loose-fallback', args, 1)
    shutil.rmtree(loose_dir)
    witness('loose-reference', args, 1)
    witness('loose-reference', title_args, 1)
