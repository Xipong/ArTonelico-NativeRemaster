import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from native_fixture_build import core_includes, runtime_core

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/retail_workload'))
from overlay import AUDIO_SOURCE, CMAKE, DESKTOP, HEADER, OWNERS, PRESENTATION as WINDOW_PRESENTATION, install
from gpu_overlay import DEVICE, PRESENTATION
from run import checked_build, wsi_accounting
from build import sha256, tree_files, write_json


def copy_owners(tree):
    for path in (*OWNERS, DESKTOP):
        dest = tree / path
        dest.parent.mkdir(parents=True, exist_ok=True)
        core = Path('upstream/runtime/core')
        source = runtime_core() / path.relative_to(core) if Path(path).is_relative_to(core) else ROOT / path
        shutil.copyfile(source, dest)


class OverlayTest(unittest.TestCase):
    sample = ('const auto sample_host=PresentationClock::now();\n'
              '    const auto sample=visual::clock.sample(sample_host,!exact_time);')

    def test_workload_requires_the_delivered_fonts(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'ps2run').write_bytes(b'fixture')
            fonts = root / 'assets/fonts'
            fonts.mkdir(parents=True)
            face = fonts / 'label.ttf'
            face.write_bytes(b'font')
            receipt = dict(binary_sha256=sha256(root / 'ps2run'), cursor_storage='embedded',
                           font_assets=tree_files(fonts))
            write_json(root / 'build-receipt.json', receipt)
            self.assertEqual(checked_build(root), receipt)
            face.write_bytes(b'changed')
            with self.assertRaisesRegex(ValueError, 'Font assets'):
                checked_build(root)

    def test_visual_clock_consumes_the_same_post_acquire_instant(self):
        for software in (False, True):
            with self.subTest(software=software), tempfile.TemporaryDirectory() as tmp:
                tree = Path(tmp)
                copy_owners(tree)
                install(tree, software)
                cmake = (tree / CMAKE).read_text()
                self.assertFalse(cmake.startswith('#include'))
                self.assertEqual(cmake.count('PS2_AUDIO_OBSERVER_HEADER'), 1)
                self.assertIn(f'set_property(SOURCE {AUDIO_SOURCE} APPEND PROPERTY COMPILE_DEFINITIONS\n'
                              '        [[PS2_AUDIO_OBSERVER_HEADER="retail_workload_clock.hpp"]])', cmake)
                window = (tree / WINDOW_PRESENTATION).read_text()
                self.assertEqual(window.count('LimiterWait measured_wait;'), 1)
                self.assertEqual(window.count('host_window::wait_until(target, frequency);'), 1)
                self.assertEqual(window.count('limiter_cpu_ns.load()'), 1)
                self.assertIn('drain_diagnostic_sources = ::at1::workload_clock::images().active ||', window)
                self.assertLess(window.index('limiter_cpu_ns.load()'), window.index('ps2::renderer::gpu::stop_presentation();'))
                source = (tree / PRESENTATION).read_text()
                self.assertIn(self.sample.replace('const auto sample=', 'auto sample='), source)
                self.assertLess(source.index('sample.time_ns = recorded.game_ns;'),
                                source.index('output.sample_time(sample.time_ns)'))
                surface = 'nullptr' if software else 'descriptor.surface'
                self.assertIn(f'device_preference({surface})', (tree / DEVICE).read_text())

    def test_incompatible_owner_fails_before_writing(self):
        for mode in ('moved', 'duplicate', 'missing audio', 'old clock'):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as tmp:
                tree = Path(tmp)
                copy_owners(tree)
                owner = tree / PRESENTATION
                source = owner.read_text()
                if mode == 'moved':
                    owner.write_text(source.replace(self.sample, ''))
                    device = tree / DEVICE
                    device.write_text(device.read_text() + self.sample)
                elif mode in ('duplicate', 'missing audio'):
                    cmake = tree / DESKTOP
                    replacement = f'{AUDIO_SOURCE} {AUDIO_SOURCE}' if mode == 'duplicate' else ''
                    cmake.write_text(cmake.read_text().replace(AUDIO_SOURCE, replacement))
                else:
                    owner.write_text(source.replace(self.sample, 'const auto sample=visual::clock.sample(PresentationClock::now(),!exact_time);'))
                before = {path: (tree / path).read_bytes() for path in OWNERS}
                with self.assertRaisesRegex(ValueError, 'Unsupported owner'):
                    install(tree, True)
                self.assertFalse((tree / HEADER).exists())
                for path, content in before.items():
                    self.assertEqual((tree / path).read_bytes(), content)


@unittest.skipUnless(shutil.which('c++') and sys.platform == 'linux', 'requires a native C++20 compiler')
class RetailClockTest(unittest.TestCase):
    def test_truncated_last_row_refused_by_both_replay_readers(self):
        with tempfile.TemporaryDirectory() as tmp:
            tree=Path(tmp)
            copy_owners(tree)
            install(tree,False)
            source=tree/'replay.cpp'
            source.write_text(r'''#include "upstream/runtime/host/retail_workload_clock.hpp"
int main(int argc, char **) {
    if (argc==2) { at1::workload_clock::Images clock; return clock.schedule.size()!=1; }
    at1::workload_clock::Audio audio; return audio.events.size()!=1;
}
''')
            exe=tree/'replay'
            subprocess.run(['c++','-std=c++20','-pthread','-I',runtime_core()/'runtime/include',str(source),'-o',str(exe)],check=True)
            env={k:v for k,v in os.environ.items() if not k.startswith(('AT1_TEST_AUDIO_', 'AT1_TEST_VISUAL_'))}
            journal=tree/'journal'
            for mode,var,row,partial in (
                (['image'],'AT1_TEST_VISUAL_REPLAY','1 1 1','2 1'),
                ([], 'AT1_TEST_AUDIO_REPLAY','P 4 0x1p+0 12','C 4 0x1p+0'),
            ):
                journal.write_text(row)
                self.assertEqual(subprocess.run([exe,*mode],env=env|{var:str(journal)}).returncode,0)
                journal.write_text(row+'\n'+partial)
                result=subprocess.run([exe,*mode],env=env|{var:str(journal)},capture_output=True,text=True)
                self.assertNotEqual(result.returncode,0)
                self.assertIn('invalid recorded',result.stderr)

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
            copy_owners(tree)
            install(tree, False)
            example = tree / 'worker.cpp'
            example.write_text(r'''
#include "upstream/runtime/core/runtime/src/render/gpu/surface_worker.hpp"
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
                            '-I' + str(tree / 'upstream/runtime/host'),
                            *('-I' + str(path) for path in core_includes()),
                            str(example), '-o', str(exe)], check=True, timeout=120)
            log = subprocess.run([exe], capture_output=True, text=True, check=True, timeout=10).stderr
            observed = wsi_accounting(log, [{}])
            self.assertEqual([event['reason'] for event in observed['wsi_returns']], ['configure', 'cancelled', 'shutdown'])
            self.assertEqual([event['acquisition'] for event in observed['wsi_returns']], [2, 3, 4])

    def test_audio_owner_delivers_frames_waits_and_pcm_to_the_observer(self):
        from native_fixture_build import NativeProgram
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp)
            copy_owners(tree)
            install(tree, False)
            source = tree / 'owner.cpp'
            source.write_text(r"""
#include "sdl_audio_host.hpp"
#include <cassert>
int main() {
    ps2sound::PipeConfig config;
    config.stretch = false;
    ps2sound::SoundPipe pipe(config);
    g_pipe = &pipe;
    std::int16_t input[]{0x0605, 0x0807, 0x0a09, 0x0c0b}, output[2]{};
    queue_audio(input, 2);
    begin_audio_frame(4.0);
    finish_audio_frame(4.0, 4.125);
    audio_callback(nullptr, reinterpret_cast<Uint8 *>(output), sizeof(output));
    assert(output[0] == input[0] && output[1] == input[1]);
    finish_audio();
    if (std::getenv("AT1_TEST_AUDIO_REPLAY")) {
        assert(pipe.stats().first == 9.5);
        assert(audio_clock().closing);
    }
}
""")
            core = runtime_core()
            runtime = ROOT / 'upstream/runtime'
            exe = NativeProgram(
                (source, core / 'host/stretch.cpp', core / 'runtime/src/os.cpp'),
                includes=(tree / HEADER.parent, 'tests/audio', runtime / 'host', runtime / 'runtime/include', 'native'),
                flags=('-O1', '-pthread', '-ffunction-sections', '-fdata-sections',
                       '-DPS2_AUDIO_OBSERVER_HEADER="retail_workload_clock.hpp"'),
                link=('-Wl,--gc-sections',), sdl=True,
            ).build(tree / 'owner')
            env = {k:v for k,v in os.environ.items() if not k.startswith('AT1_TEST_AUDIO_')}
            tape = tree / 'clock.tsv'
            subprocess.run([exe], env=env | {'AT1_TEST_AUDIO_RECORD':str(tape)}, check=True, timeout=10)
            rows = [line.split() for line in tape.read_text().splitlines()]
            self.assertEqual([row[:2] for row in rows], [['P','2'], ['F','0'], ['W','0'], ['C','4']])
            self.assertEqual([float.fromhex(row[2]) for row in rows[1:3]], [4.0, 0.125])
            # Replay must supply the recorded timestamp to the real render callback.
            rows[-1][2] = (9.5).hex()
            tape.write_text(''.join(' '.join(row) + '\n' for row in rows))
            replay = subprocess.run([exe], capture_output=True, text=True, timeout=10,
                                    env=env | {'AT1_TEST_AUDIO_REPLAY':str(tape), 'AT1_TEST_AUDIO_VALIDATE':'1'})
            self.assertEqual(replay.returncode, 0, replay.stderr)
            self.assertIn('spu_pcm_sha256=' + hashlib.sha256(bytes(range(5,13))).hexdigest(), replay.stderr)
            self.assertIn('pcm_sha256=' + hashlib.sha256(bytes(range(5,9))).hexdigest(), replay.stderr)

    def test_record_and_replay_observes_real_callback_content(self):
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp)
            copy_owners(tree)
            install(tree, False)
            example = tree / 'example.cpp'
            example.write_text(r"""
#include PS2_AUDIO_OBSERVER_HEADER
int main() {
    auto &audio = host_window::audio_clock();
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
            subprocess.run(['c++', '-std=c++20', '-pthread', '-I' + str(tree / HEADER.parent),
                            '-I', runtime_core() / 'runtime/include',
                            '-DPS2_AUDIO_OBSERVER_HEADER="retail_workload_clock.hpp"',
                            str(example), '-o', str(exe)], check=True)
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
