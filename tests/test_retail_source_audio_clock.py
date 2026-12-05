"""Native readiness replay holds early decoded data and joins late workers."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

class RetailSourceAudioClock(unittest.TestCase):
    def test_record_and_replay_native_availability(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            exe = directory / 'clock'
            subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-pthread',
                            '-I' + str(ROOT / 'tools/retail_workload'),
                            str(ROOT / 'tests/retail_source_audio_clock.cpp'), '-o', str(exe)], check=True)

            def run(mode, tape, case, check=True):
                env = os.environ.copy()
                for key in ('AT1_TEST_AUDIO_RECORD', 'AT1_TEST_AUDIO_REPLAY'):
                    env.pop(key, None)
                env['AT1_TEST_AUDIO_' + mode] = str(directory / tape)
                return subprocess.run([str(exe), case], cwd=directory, env=env, capture_output=True,
                                      text=True, check=check, timeout=15)

            run('RECORD', 'full', 'normal')
            replay = run('REPLAY', 'full', 'normal')
            self.assertIn('lane=voice ready=1 empty=2 waited=1 held=1 events=3', replay.stderr)
            self.assertIn('lane=music ready=2 empty=1 waited=2 held=1 events=3', replay.stderr)
            self.assertEqual(len((directory / 'full.sources.tsv').read_text().splitlines()), 6)
            wrong = run('REPLAY', 'full', 'wrong-cue', check=False)
            self.assertNotEqual(wrong.returncode, 0)
            self.assertIn('ADX request or mixer cursor diverged', wrong.stderr)
            incomplete = run('REPLAY', 'full', 'empty', check=False)
            self.assertNotEqual(incomplete.returncode, 0)
            self.assertIn('incomplete ADX decision replay', incomplete.stderr)

            run('RECORD', 'player', 'threaded-player')
            fast = run('REPLAY', 'player', 'threaded-player')
            self.assertEqual(fast.stderr.count('[source-audio-clock] lane='), 2)
            self.assertEqual((directory / 'player.sources.tsv').read_bytes(), (directory / 'full.sources.tsv').read_bytes())

            run('RECORD', 'empty', 'empty')
            self.assertEqual((directory / 'empty.sources.tsv').read_bytes(), b'')
            empty = run('REPLAY', 'empty', 'empty')
            for lane in ('music', 'voice'):
                self.assertIn(f'lane={lane} ready=0 empty=0 waited=0 held=0 events=0', empty.stderr)
