import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/retail_workload'))
from overlay import GPU, WORKER, gpu_owners, install, transform, window_owners
from gpu_overlay import DISPLAY, transform_display


@unittest.skipUnless(shutil.which('c++') and sys.platform == 'linux', 'requires a native C++20 compiler')
class RetailClockTest(unittest.TestCase):
    def test_visual_clock_consumes_the_same_post_acquire_instant(self):
        owners = {path: (ROOT / path).read_text() for path in gpu_owners(ROOT)}
        presentation = DISPLAY / 'presentation.cpp'
        source = owners[presentation]
        def observed(text):
            return transform_display(owners | {presentation: text}, False, transform)[presentation]
        saved = 'const auto sample_host=PresentationClock::now();'
        sample = 'const auto sample=visual::clock.sample(sample_host,!exact_time);'
        self.assertIn(saved + '\n    ' + sample, source)
        self.assertIn(sample.removeprefix('const '), observed(source))
        inline = sample.replace('sample_host', 'PresentationClock::now()')
        historical = source.replace(saved + '\n    ' + sample, inline)
        self.assertIn(inline.removeprefix('const '), observed(historical))
        with self.assertRaisesRegex(ValueError, 'Unsupported gpu owner'):
            observed(source.replace(saved, 'const auto sample_host=unknown_clock();'))

    def test_record_and_replay_observes_real_callback_content(self):
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp)
            # Exercise the installed header location used by both game owners.
            for path in (WORKER, 'native/at1_sha256.hpp', *window_owners(ROOT), *gpu_owners(ROOT)):
                dest = tree / path
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(ROOT / path, dest)
            install(tree, False)
            example = tree / 'example.cpp'
            example.write_text(r"""
#include "upstream/runtime/host/retail_workload_clock.hpp"
int main() {
    auto &audio = at1::workload_clock::audio();
    unsigned char output[4] = {};
    const unsigned char producer[4] = {5,6,7,8};
    audio.event('P', 1, 4.0, nullptr, [](double) {}, producer);
    audio.event('F', 0, 4.2, nullptr, [](double) {});
    audio.event('W', 0, 0.01, nullptr, [](double) {});
    audio.event('C', 4, 4.5, output, [&](double t) {
        for(unsigned i=0;i<4;++i) output[i]=static_cast<unsigned char>(i+2*t);
    });
    audio.before_close();
    audio.finish();
}
""")
            exe = tree / 'example'
            subprocess.run(['c++','-std=c++20', '-pthread', str(example), '-o', str(exe)], check=True)
            tape = str(tree / 'audio.tsv')
            env = {k:v for k,v in os.environ.items() if not k.startswith('AT1_TEST_AUDIO_')}
            digest = hashlib.sha256(bytes([9,10,11,12])).hexdigest()
            for extra in ({'AT1_TEST_AUDIO_RECORD':tape},
                          {'AT1_TEST_AUDIO_REPLAY':tape,'AT1_TEST_AUDIO_VALIDATE':'1'}):
                log = subprocess.run([exe], env=env | extra, capture_output=True, text=True, check=True).stderr
                self.assertIn(f'pcm_sha256={digest}', log)
                self.assertIn('spu_pcm_sha256='+hashlib.sha256(bytes([5,6,7,8])).hexdigest(),log)
                self.assertIn('audio_events=4 delivered_bytes=4 checked=1', log)
            replay = subprocess.run([exe], env=env | {'AT1_TEST_AUDIO_REPLAY':tape},
                                    capture_output=True, text=True, check=True)
            self.assertIn('delivered_bytes=4 checked=0', replay.stderr)
            self.assertNotIn('pcm_sha256=', replay.stderr)


if __name__ == '__main__':
    unittest.main()
