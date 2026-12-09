"""Compare a verified battle atlas and authored high-resolution name rasters."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import unittest

import pytest

TOOLS = Path(__file__).resolve().parents[2] / 'tools'
sys.path.insert(0, str(TOOLS))
import compare_battle_typography as c


class IndexedColorTest(unittest.TestCase):
    def test_t8_csm1_palette(self):
        data=bytearray(16+48+256+1024);data[:4]=b'TIM2';data[4]=4
        struct.pack_into('<H',data,6,1)
        struct.pack_into('<IIIHH4BHHQQ',data,16,48+256+1024,1024,256,48,256,0,1,3,5,16,16,19<<20,0)
        data[64:320]=bytes(range(256))
        for i in range(256):data[320+i*4:324+i*4]=bytes([i,255-i,i//2,i%129])
        rgba,w,h=c.decode_linear_indexed(data)
        self.assertEqual((w,h),(16,16))
        for i in range(256):
            # Independent 32-entry CLUT groups exchange the middle octets.
            group,within=divmod(i,32)
            order=list(range(8))+list(range(16,24))+list(range(8,16))+list(range(24,32))
            stored=group*32+order[within]
            self.assertEqual(rgba[i*4:i*4+4],data[320+stored*4:324+stored*4])
        for offset,value in [(34,0x83),(35,4),(30,16),(40,0)]:
            bad=bytearray(data);bad[offset]=value
            if offset==40:struct.pack_into('<Q',bad,40,(19<<20)|(1<<55))
            with self.subTest(offset=offset),self.assertRaises(ValueError):c.decode_linear_indexed(bad)
        with self.assertRaises(ValueError):c.decode_linear_t4(data)
        data[323]=255
        with self.assertRaisesRegex(ValueError, 'source alpha domain'):
            c.decode_linear_indexed(data)
        effect,_,_=c.decode_linear_indexed(data, max_palette_alpha=255)
        self.assertEqual(effect[3], 255)


def compare(extent, names, threshold=8):
    return subprocess.run([sys.executable, TOOLS / 'compare_battle_typography.py',
                           '--original-atlas-extent', extent, '--native-names', names,
                           '--alpha-threshold', str(threshold)], capture_output=True, text=True, timeout=30)


def test_cli_refuses_unverified_atlas(tmp_path):
    atlas = tmp_path / 'atlas.lzr'
    for size in (0, 10267, 10268):
        atlas.write_bytes(bytes(size))
        result = compare(atlas, tmp_path)
        assert result.returncode == 2 and not result.stdout


def test_measure_native_names_against_retail_atlas(tmp_path):
    source = os.getenv('AT1_BATTLE_ATLAS_EXTENT')
    if not source:
        pytest.skip('supply the original compressed battle atlas in AT1_BATTLE_ATLAS_EXTENT')
    atlas = Path(source).resolve(strict=True)
    for index in range(8):
        pixels = bytearray(256 * 72 * 4)
        if index:
            for y in range(8, 24):
                for x in range(4, 20):
                    pixels[(y * 256 + x) * 4 + 3] = 64
        (tmp_path / f'name-{index}.rgba').write_bytes(pixels)
    result = compare(atlas, tmp_path)
    assert result.returncode == 0, result.stderr
    report = json.loads(result.stdout)
    assert report['names'][0]['native']['empty']
    for entry in report['names'][1:]:
        assert entry['native']['ink_bounds'] == [1, 2, 5, 6]
        assert entry['native']['alpha_area'] == 8
        assert entry['native']['centroid'] == [3, 4]
    high = compare(atlas, tmp_path, 65)
    assert high.returncode == 0, high.stderr
    assert all(entry['native']['empty'] for entry in json.loads(high.stdout)['names'])
    (tmp_path / 'name-7.rgba').write_bytes(b'bad')
    assert compare(atlas, tmp_path).returncode == 2
