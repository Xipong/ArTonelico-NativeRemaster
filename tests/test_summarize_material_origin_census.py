"""Retained census comparison and a small partial-write lineage control."""
from hashlib import sha256
from pathlib import Path
import sys
from zipfile import ZipFile

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from summarize_material_origin_census import check_assets, summarize


def test_partial_clut_preserves_preceding_writer():
    text = '''[at1-tail-work] source=17 serial=19 raw=3 clut=1/1 raster=1/1 decode=1/1 upload=0/0 pc_scene=1 decode_requests=2
[material-census] kind=submit source=17 serial=19 commands=3
[material-census] kind=reader serial=19 command=2 setup=32 textured=1 psm=1b tbp=2000 slot=7 cpsm=0 csa=0 decoded_offset=1024 new_decode=1 proof=not-probed
[material-census] kind=command serial=19 command=0 pipeline=load_clut active=1
[material-census] kind=clut serial=19 command=0 record=0 active=1 from=5 to=6 cbp=10 cpsm=0 csm=0 first=0 entries=256
[material-census] kind=clut serial=19 command=0 record=1 active=1 from=6 to=7 cbp=20 cpsm=0 csm=0 first=0 entries=16
[material-census] kind=command serial=19 command=1 pipeline=decode active=1
[material-census] kind=decode serial=19 command=1 record=0 setup=32 slot=7 psm=1b tbp=2000 cpsm=0 csa=0 dst=1024
[material-census] kind=decode serial=19 command=1 record=1 setup=72 slot=5 psm=24 tbp=0 cpsm=2 csa=0 dst=2048
[material-census] kind=command serial=19 command=2 pipeline=raster active=1
'''
    report = summarize(text, b'', 17, {0x10})
    assert report['selected_only_clut_dispatches'] == 0
    assert report['selected_mixed_clut_dispatches'] == [0]
    one, two = report['decode']
    assert one['fresh_entries'] == 16 and one['unknown_entries'] == 0
    assert {x['cbp']: x['entries'] for x in one['writers']} == {'10': 240, '20': 16}
    assert two['unknown_entries'] == 16 and two['fresh_entries'] == 0 and two['writers'] == []
    with pytest.raises(ValueError, match='decode consumer setup mismatch'):
        summarize(text.replace('setup=32 slot=7', 'setup=32 slot=6'), b'', 17, set())
    with pytest.raises(ValueError, match='census gap'):
        summarize(text + '[material-census] gap=render-row-limit\n', b'', 17, set())


def test_journal_exact_range_and_digest():
    payload = b'\x10\0\0\0\x09\0\0\0'
    row = dict(kind='asset', id='3', ee='8', offset='0', bytes='8', stored='1', format='TIM', sha256=sha256(payload).hexdigest())
    assert check_assets([row], payload)[0]['sha256'] == row['sha256']
    with pytest.raises(ValueError, match='SHA-256 mismatch'):
        check_assets([row], payload[:-1] + b'\xff')
    with pytest.raises(ValueError, match='unclaimed bytes'):
        check_assets([row], payload + payload)


def test_retained_late_census():
    path = ROOT.parents[1] / ('logs/agent-runs/at1-late-native-material-live-census-'
                            '6a348265c665446b917215e335a7042a/kept/out')
    if not (path / 'public-probe.zip').is_file() or not (path / 'material-origin.bin').is_file():
        pytest.skip('requires the project-local retained real census')
    with ZipFile(path / 'public-probe.zip') as z:
        report = summarize(z.read('native.log').decode(), (path / 'material-origin.bin').read_bytes(),
                           33151, {0x2C90, 0x2C94})
    assert report['serial'] == 33365 and report['raw_commands'] == 336 and report['pc_scene']
    assert report['active_dispatches'] == {'load_clut': 176, 'snapshot': 2, 'raster': 157, 'decode': 1}
    assert report['selected_only_clut_dispatches'] == 169
    assert report['selected_mixed_clut_dispatches'] == [7, 27, 29, 332]
    assert report['clut_records_by_cbp']['2c90'] == report['clut_records_by_cbp']['2c94'] == 167
    rows = {x['tbp']: x for x in report['indexed_raster_setups'] if x['last_slot_writer_cbp'] in report['selected_cbps']}
    assert rows['3780']['setup_with_decoded_color'] == rows['3780']['setup_slot_range_entirely_fresh'] == 143
    assert rows['37c0']['setup_in_place'] == rows['37c0']['setup_slot_range_entirely_fresh'] == 109
    assert [r['slot'] for r in report['decode']] == [911, 912, 913, 916, 917, 918, 920, 922, 923]
    assert all(r['unknown_entries'] == 0 and r['fresh_entries'] == (256 if r['psm'] == '1b' else 16)
               for r in report['decode'])
    assert len(report['assets']) == 151
    assert report['journal_sha256'] == '8946878dbfa81d6455225f4bfa5974b0ff3277a9c8bff476767bb56ab7d98cf2'
