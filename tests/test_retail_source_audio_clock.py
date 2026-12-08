"""Native readiness replay holds early decoded data and joins late workers."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

sys.path.insert(0, str(ROOT / 'tools/retail_workload'))
from source_audio_overlay import SOURCE_AUDIO, render


class RetailSourceAudioClock(unittest.TestCase):
    def test_observe_both_native_adx_publication_contracts(self):
        source = (ROOT / SOURCE_AUDIO).read_text()
        current = render(source)
        self.assertIn('chunk.ready.wait(false, std::memory_order_acquire);', current)
        self.assertIn('const bool actual = slot.clip || (slot.request', current)
        for flag in ('chunk.ready', 'work->ready', 'slot.request->ready'):
            self.assertEqual(current.count(f'{flag}.notify_all();'), 1)
        with self.assertRaisesRegex(ValueError, 'observer anchor changed'):
            render(source.replace('work->ready.store(true,', 'work->ready.store(success,'))
        with self.assertRaisesRegex(ValueError, 'released-chunk refill'):
            render(source.replace('music_loader->set(index, slot.stream);', 'submit_music(slot);', 1))

        historical = """ready.store(true, std::memory_order_release);
    }
};

class Loader
if (!chunk.ready.load(std::memory_order_acquire)) {
bool produced = mix_music(bus, frames);
if (slot.phase == Phase::queued) ready(slot);
"""
        previous = render(historical)
        self.assertIn('slot.stream->scheduled.wait(true, std::memory_order_acquire);', previous)
        self.assertIn('if (slot.phase == Phase::queued && slot.request)', previous)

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
            run('REPLAY', 'full', 'normal')
            self.assertEqual(len((directory / 'full.sources.tsv').read_text().splitlines()), 6)
            wrong = run('REPLAY', 'full', 'wrong-cue', check=False)
            self.assertNotEqual(wrong.returncode, 0)
            self.assertIn('ADX request or mixer cursor diverged', wrong.stderr)
            incomplete = run('REPLAY', 'full', 'empty', check=False)
            self.assertNotEqual(incomplete.returncode, 0)
            self.assertIn('incomplete ADX decision replay', incomplete.stderr)

            run('RECORD', 'player', 'threaded-player')
            run('REPLAY', 'player', 'threaded-player')
            self.assertEqual((directory / 'player.sources.tsv').read_bytes(), (directory / 'full.sources.tsv').read_bytes())

            run('RECORD', 'empty', 'empty')
            self.assertEqual((directory / 'empty.sources.tsv').read_bytes(), b'')
            empty = run('REPLAY', 'empty', 'empty')
            for lane in ('music', 'voice'):
                self.assertIn(f'lane={lane} ready=0 empty=0 waited=0 held=0 events=0', empty.stderr)
