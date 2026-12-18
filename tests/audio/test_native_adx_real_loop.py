"""Decode three retail tracks and compare CPU state, PCM and repeated loop boundaries."""
from pathlib import Path
import struct
import tempfile
import unittest

from adx_block_oracle import RetailAdx

# Aligned loop, partial final loop block, partial final track block.
TRACKS = {85: (2425504, 114848, 2418848), 17: (913432, 169792, 897368),
          32: (2969608, 389792, 2949792)}


class RealADXLoop(RetailAdx):
    def test_retail_loops(self):
        with tempfile.TemporaryDirectory() as folder:
            tmp = Path(folder)
            exe = self.build(tmp, 'loop')
            for member, geometry in TRACKS.items():
                with self.subTest(member=member):
                    header, frames, offset, history, data = self.read_track(member)
                    self.assertEqual(struct.unpack_from('>H', header, 34)[0], 1)
                    start, start_byte, end, end_byte = struct.unpack_from('>4I', header, 40)
                    self.assertEqual((frames, start, end), geometry)
                    self.assertEqual(start_byte, offset + start // 32 * 36)
                    self.assertEqual(end_byte, offset + ((end + 31) // 32) * 36)
                    blocks = (frames + 31) // 32
                    record = self.record((member, *geometry), history, data)
                    report = self.report(exe, [record], tmp / 'reference.wav')
                    self.assertEqual((report['member'], report['blocks']), (member, blocks))
                    self.assertTrue(report['full_cpu_and_ram_equal'])
                    self.assertTrue(report['saved_history_seam_equal'])
                    self.assertEqual(report['catalog_seam_wraps'], 3)
                    if member == 85:
                        self.assertTrue(report['zero_history_changed_seam'])


if __name__ == '__main__':
    unittest.main()
