"""Native readiness replay holds early decoded data and joins late workers."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest
from native_fixture_build import runtime_core

ROOT = Path(__file__).resolve().parents[1]

sys.path.insert(0, str(ROOT / 'tools/retail_workload'))
from source_audio_overlay import SOURCE_AUDIO, SOURCE_AUDIO_HEADER, WINDOW, install, render


class RetailSourceAudioClock(unittest.TestCase):
    def test_observe_both_native_adx_publication_contracts(self):
        with tempfile.TemporaryDirectory() as temp:
            tree = Path(temp)
            for path in (SOURCE_AUDIO, WINDOW):
                (tree / path).parent.mkdir(parents=True, exist_ok=True)
                (tree / path).write_bytes((ROOT / path).read_bytes())
            install(tree)
            mixer = (tree / SOURCE_AUDIO).read_text()
            shutdown = (tree / WINDOW).read_text()
            self.assertEqual((tree / SOURCE_AUDIO_HEADER).read_bytes(),
                             (ROOT / 'tools/retail_workload/source_audio_clock.hpp').read_bytes())
            owner = (runtime_core() / 'host/window/run.inl').read_text()
            self.assertIn('finish_audio();\n    if (options.after_audio) options.after_audio(result);', owner)
            self.assertLess(owner.index('options.after_audio(result);'), owner.index('std::_Exit(result);'))
            self.assertIn('settings.after_audio = []([[maybe_unused]] int status) {\n'
                          '            ::at1::workload_clock::finish_native_adx_clock();', shutdown)
            self.assertIn('native_adx_clock.begin(game_tick, static_cast<unsigned>(frames));', mixer)
            self.assertIn('ready.wait(false, std::memory_order_acquire);', mixer)
            self.assertIn('const bool actual = slot.clip || (slot.request', mixer)
            for flag, indent in (('chunk.ready', 12), ('ready', 8)):
                pad = ' ' * indent
                self.assertEqual(mixer.count(f'{pad}{flag}.store(true, std::memory_order_release);\n'
                                             f'{pad}{flag}.notify_all();'), 1)
            for flag in ('chunk.ready', 'slot.request->ready'):
                self.assertEqual(mixer.count(f'wait_for_audio({flag})'), 1)

    def test_refuse_missing_producer_or_duplicate_fetch(self):
        source = (ROOT / SOURCE_AUDIO).read_text()
        for flag in ('chunk.ready', 'ready'):
            with self.subTest(flag=flag), self.assertRaisesRegex(ValueError, 'observer anchor changed'):
                render(source.replace(f' {flag}.store(true,', f' {flag}.store(success,'))
        refill = 'music_loader.set(index, slot.stream);'
        no_fetch = source.replace(refill, '', 1)
        for changed in (no_fetch, no_fetch.replace(refill, refill + '\n' + refill),
                        source.replace('chunk.ready.store(false,', 'chunk.ready.store(true,')):
            with self.assertRaisesRegex(ValueError, 'released-chunk refill'):
                render(changed)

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
            self.assertIn('lane=music ready=2 empty=1 waited=2 held=1 events=3', replay.stderr)
            self.assertIn('lane=voice ready=1 empty=2 waited=1 held=1 events=3', replay.stderr)
            expected = [f'{lane} {n+1} {10000+n} 64 {cue} {64*n} {int(ready)}' for n in range(3)
                        for lane, cue, ready in (('V', '1 2 75', n == 1), ('M', '0 0 26', n != 2))]
            self.assertEqual((directory / 'full.sources.tsv').read_text().splitlines(), expected)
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
