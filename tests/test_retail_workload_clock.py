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
from run import wsi_accounting


@unittest.skipUnless(shutil.which('c++') and sys.platform == 'linux', 'requires a native C++20 compiler')
class RetailClockTest(unittest.TestCase):
    def test_return_journal_cannot_hide_a_lost_displayed_output(self):
        event = '[workload-wsi-return] return=1 acquisition=3 phase=discarding reason=shutdown\n'
        footer = '[workload-wsi-retired] acquired=3 presented=2 returned=1\n'
        outputs = [{}, {}]
        observed = wsi_accounting(event + footer, outputs)
        self.assertEqual(observed['wsi_returns'], [dict(acquisition=3, phase='discarding', reason='shutdown')])
        malformed = (footer, event + footer.replace('returned=1', 'returned=2'),
                     event.replace('acquisition=3', 'acquisition=4') + footer,
                     event.replace('reason=shutdown', 'reason=unknown') + footer,
                     event + event.replace('return=1', 'return=2') + footer.replace('acquired=3', 'acquired=4').replace('returned=1', 'returned=2'))
        for text in malformed:
            with self.subTest(text=text), self.assertRaises(ValueError):
                wsi_accounting(text, outputs)
        with self.assertRaisesRegex(ValueError, 'fully presented'):
            wsi_accounting(event + footer, outputs[:1])

    def test_worker_observer_returns_only_the_owned_unpresented_acquisition(self):
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp)
            for path in (WORKER, 'native/at1_sha256.hpp', *window_owners(ROOT), *gpu_owners(ROOT)):
                dest = tree / path
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(ROOT / path, dest)
            install(tree, False)
            example = tree / 'worker.cpp'
            example.write_text(r'''
#include "upstream/runtime/runtime/src/render/gpu/surface_worker.hpp"
#include <cassert>
static auto image=reinterpret_cast<At1VkTexture>(17);
static unsigned releases{};
extern "C" void at1VkSurfaceGetCurrentTexture(At1VkSurface,At1VkBool,At1VkSurfaceTexture *out) {
    out->texture=image; out->status=At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal;
}
extern "C" At1VkStatus at1VkSurfacePresent(At1VkSurface) { return At1VkStatus_Success; }
extern "C" void at1VkTextureRelease(At1VkTexture texture) { assert(texture==image); ++releases; }
extern "C" void at1VkSurfaceConfigurePreservingContents(At1VkSurface,const At1VkSurfaceConfiguration *) {}
extern "C" void at1VkSurfaceRelease(At1VkSurface) {}
extern "C" At1VkSurface at1VkCreateSurface(At1VkInstance,const At1VkSurfaceDescriptor *) { return nullptr; }
int main() {
    using ps2::renderer::gpu::SurfaceWorker;
    auto surface=reinterpret_cast<At1VkSurface>(13);
    {
        SurfaceWorker worker(nullptr);
        worker.acquire(surface); worker.wait();
        assert(worker.take_image()->image.texture==image);
        worker.begin_submission(surface,image); worker.accepted(SurfaceWorker::Clock::now());
        worker.wait(); assert(worker.take_completion()->status==At1VkStatus_Success);
        worker.acquire(surface); worker.wait();
        auto config=AT1_VK_SURFACE_CONFIGURATION_INIT;
        worker.configure(surface,config); worker.wait();
        worker.acquire(surface); worker.wait(); worker.discard_acquisition(); worker.wait();
        worker.acquire(surface); worker.wait(); // Destructor returns this unused preacquisition.
    }
    assert(releases==4);
    assert(at1::workload_clock::wsi_acquired==4 && at1::workload_clock::wsi_presented==1 && at1::workload_clock::wsi_returned==3);
    std::fputs("[workload-wsi-retired] acquired=4 presented=1 returned=3\n",stderr);
}
''')
            exe = tree / 'worker'
            runtime = ROOT / 'upstream/runtime'
            subprocess.run(['c++', '-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread',
                            '-I' + str(runtime / 'runtime/include'),
                            '-I' + str(runtime / 'engine/vulkan/include'),
                            str(example), '-o', str(exe)], check=True, timeout=120)
            log = subprocess.run([exe], capture_output=True, text=True, check=True, timeout=10).stderr
            observed = wsi_accounting(log, [{}])
            self.assertEqual([event['reason'] for event in observed['wsi_returns']], ['configure', 'cancelled', 'shutdown'])
            self.assertEqual([event['acquisition'] for event in observed['wsi_returns']], [2, 3, 4])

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
