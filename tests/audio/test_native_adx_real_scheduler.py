"""Original 16-slot dispatch on private retail ADX prefixes."""
from pathlib import Path
import tempfile
import unittest

from adx_block_oracle import RetailAdx


class RealScheduler(RetailAdx):
    def test_actual_scheduler(self):
        records = []
        for member in range(len(self.tracks)):
            _, frames, _, history, data = self.read_track(member, prefix=8)
            self.assertGreaterEqual(frames, 256)
            records.append(self.record((member,), history, data))
        with tempfile.TemporaryDirectory() as folder:
            report = self.report(self.build(Path(folder), 'scheduler'), records, timeout=90)
        self.assertEqual(report['tracks'], 121)
        self.assertEqual(report['cases'], 24)
        self.assertGreaterEqual(report['completed_jobs'], 121)
        self.assertGreater(report['native_pairs'], 0)


if __name__ == '__main__':
    unittest.main()
