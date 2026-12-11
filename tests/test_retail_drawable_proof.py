import json
from pathlib import Path
import sys
import tempfile
import threading
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'tools/retail_workload'), str(ROOT / 'tools')]
from drawable_proof import consume


class DrawableProofTest(unittest.TestCase):
    def populate(self, folder, altered=False):
        folder.mkdir()
        for ordinal, source in enumerate((951, 952, 953), 1):
            directory = folder / 'pictures' / str(ordinal)
            directory.mkdir(parents=True)
            header = (f'P6\n# native-vulkan-drawable source_frame={source} source=2x1 '
                      'viewport=0,0,2,1 blit_flags=0x80000005\n2 1\n255\n').encode()
            pixels = bytes([ordinal + int(altered and ordinal == 2)] * 6)
            (directory / f'present_{source:05d}.ppm').write_bytes(header + pixels)

    def test_retains_first_real_difference_without_omitting_later_drawables(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            baseline, candidate = root / 'main', root / 'candidate'
            self.populate(baseline)
            self.populate(candidate, altered=True)
            finished = threading.Event()
            finished.set()
            before = consume(baseline, [951, 952, 953], set(), 2, 1, finished)
            reference = [json.loads(row) for row in (baseline / 'display-hashes.jsonl').read_text().splitlines()]
            after = consume(candidate, [951, 952, 953], {1}, 2, 1, finished, reference=reference)
            self.assertEqual(after['checked_drawables'], 3)
            self.assertNotEqual(before['all_output_sha256'], after['all_output_sha256'])
            self.assertEqual(set(after['pixels']), {1, 2})
            self.assertEqual(after['first_output_difference']['source_frame'], 952)
            self.assertEqual(after['first_output_difference'], json.loads((candidate / 'first-output-difference.json').read_text()))
            self.assertTrue((candidate / 'pictures/2/present_00952.ppm').is_file())
            self.assertFalse((candidate / 'pictures/3').exists())
            self.assertEqual(len((candidate / 'display-hashes.jsonl').read_text().splitlines()), 3)

    def test_incomplete_or_wrong_reference_plan_is_rejected(self):
        with tempfile.TemporaryDirectory() as name:
            folder = Path(name) / 'candidate'
            self.populate(folder)
            finished = threading.Event()
            finished.set()
            for reference in ([], [{'output':i, 'source_frame':999} for i in range(1, 4)]):
                with self.subTest(reference=reference), self.assertRaisesRegex(ValueError, 'Reference drawable journal'):
                    consume(folder, [951, 952, 953], set(), 2, 1, finished, reference=reference)
            self.assertFalse((folder / 'display-hashes.jsonl').exists())
            (folder / 'pictures/2/present_00952.ppm').unlink()
            with self.assertRaises(FileNotFoundError):
                consume(folder, [951, 952, 953], set(), 2, 1, finished)


if __name__ == '__main__':
    unittest.main()
