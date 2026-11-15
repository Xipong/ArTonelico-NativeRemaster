"""Check capture comparison on short and nonstandard real-log-shaped inputs."""
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / 'tools/compare_frame_timing.py'
spec = importlib.util.spec_from_file_location('compare_frame_timing', TOOL)
timing = importlib.util.module_from_spec(spec)
spec.loader.exec_module(timing)


class CompareFrameTiming(unittest.TestCase):
    def test_distribution_includes_true_median_and_nearest_rank_tails(self):
        rows = {frame: {'frame': frame, 'wall_ms': float(frame), 'cpu_ms': .1,
                        'wait_window_ms': 0., 'wait_sound_ms': 0., 'shapes': 1,
                        'interpreted': 0, 'audio_ms': 10.}
                for frame in range(1, 101)}
        summary = timing.summarize(rows, 1, 100)
        self.assertEqual(summary['wall_median_ms'], 50.5)
        self.assertEqual(summary['wall_p95_ms'], 95.)
        self.assertEqual(summary['wall_p99_ms'], 99.)
        self.assertEqual(summary['wall_max_ms'], 100.)
        self.assertEqual(summary['samples'], 100)

    def test_default_uses_complete_capture_without_game_specific_offsets(self):
        with tempfile.TemporaryDirectory(prefix='frame-comparison-') as folder:
            directory = Path(folder)
            sources = [directory / name for name in ('before.txt', 'after.txt')]
            for path in sources:
                path.write_text(' '.join(timing.COLUMNS) + '\n' + ''.join(
                    f'{frame} 16.7 3.0 1.0 1.0 100 0 20\n' for frame in range(400, 405)))
            output = directory / 'result.json'
            result = subprocess.run([sys.executable, str(TOOL), '--before', str(sources[0]),
                                     '--after', str(sources[1]), '--output', str(output)],
                                    text=True, capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr)
            data = json.loads(output.read_text())
            self.assertEqual(list(data['ranges']), ['400:404'])
            summary = data['ranges']['400:404']['after']
            self.assertEqual(summary['samples'], 5)
            self.assertEqual(summary['wall_p99_ms'], 16.7)

    def test_mismatched_frame_identities_are_refused_before_output(self):
        with tempfile.TemporaryDirectory(prefix='frame-comparison-') as folder:
            directory = Path(folder)
            sources = [directory / name for name in ('before.txt', 'after.txt')]
            for path, first in zip(sources, (1, 2)):
                path.write_text(' '.join(timing.COLUMNS) + f'\n{first} 16 3 1 1 100 0 20\n')
            output = directory / 'result.json'
            result = subprocess.run([sys.executable, str(TOOL), '--before', str(sources[0]),
                                     '--after', str(sources[1]), '--output', str(output)],
                                    text=True, capture_output=True, timeout=30)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('frame identities differ', result.stderr)
            self.assertFalse(output.exists())


if __name__ == '__main__':
    unittest.main()
