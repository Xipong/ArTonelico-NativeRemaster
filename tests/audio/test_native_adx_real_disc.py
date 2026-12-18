"""Compare installed ADX prefixes with the retail decoder."""
from pathlib import Path
import tempfile
import unittest

from adx_block_oracle import RetailAdx


class RealADX(RetailAdx):
    def test_seeded_retail_blocks_against_original(self):
        records = []
        nonzero = 0
        for member in range(len(self.tracks)):
            _, _, _, history, data = self.read_track(member, prefix=256)
            nonzero += any(history)
            records.append(self.record((member, len(data) // 36), history, data))
        self.assertEqual(nonzero, 13)
        with tempfile.TemporaryDirectory() as folder:
            report = self.report(self.build(Path(folder), 'disc'), records)
        self.assertEqual(report['tracks'], 121)
        self.assertEqual(report['blocks'], 121 * 256)
        self.assertEqual(report['nonzero_history_tracks'], 13)
        self.assertGreater(report['zero_seed_changed_first_block'], 0)


if __name__ == '__main__':
    unittest.main()
