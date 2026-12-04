"""Check capture comparison on short and nonstandard real-log-shaped inputs."""
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[3]
TOOL = ROOT / 'tools/compare_frame_timing.py'
spec = importlib.util.spec_from_file_location('compare_frame_timing', TOOL)
timing = importlib.util.module_from_spec(spec)
spec.loader.exec_module(timing)


class CompareFrameTiming(unittest.TestCase):
    def test_native_frame_log_and_archived_baseline_share_timing(self):
        with tempfile.TemporaryDirectory() as folder:
            path=Path(folder)/'timing.txt'
            path.write_text(' '.join(timing.COLUMNS)+'\n1 16.7 3 1 1 100 20\n')
            native=timing.summarize(timing.load(path),1,1)
            self.assertNotIn('interpreted',native)
            path.write_text(' '.join(timing.ARCHIVED_COLUMNS)+'\n1 16.7 3 1 1 100 8 20\n')
            archived=timing.summarize(timing.load(path),1,1)
            self.assertEqual(archived.pop('interpreted'),8)
            self.assertEqual(native,archived)

    def test_pipeline_requires_completed_gpu_journal_and_same_executable(self):
        source = (
            '[native-source-ack-route] begin\n'
            '[native-source-ack] frame=1 nanoseconds=1000000\n'
            '[native-source-ack] frame=2 nanoseconds=17000000\n'
            '[native-source-ack-route] end records=2\n'
        )
        timestamps = (
            '[at1-gpu-queue] begin samples=2 period_ns=1\n'
            '[at1-gpu-queue] submit=1 elapsed_ns=1000000\n'
            '[at1-gpu-queue] submit=3 elapsed_ns=3000000\n'
        )
        with tempfile.TemporaryDirectory() as folder:
            cpu, gpu = (Path(folder) / f'{mode}.zip' for mode in ('cpu', 'gpu'))

            def write(path, extra, *, sha='exe'):
                report = {
                    'pipeline_timing': {'mode': path.stem, 'adapter': 'reference adapter'},
                    'exit_code': 0, 'requested_frames': 2, 'observed_frames': 2,
                    'speed_limiter': 'enabled', 'runner_sha256': sha,
                    'gpu_backend': {'actual': 'vulkan'}, 'surface_presentation': {},
                    'presentation_settings': {}, 'audio_output': {}, 'language': 'japanese',
                    'hd_disabled': True, 'resource_pack': None, 'qa_card_seed_sha256': None,
                    'private_launch': {'cpu_times_valid': True, 'cpu_seconds': .02, 'wall_seconds': .03},
                }
                with ZipFile(path, 'w') as archive:
                    archive.writestr('public-probe.json', json.dumps(report))
                    archive.writestr('native.log', source + extra)

            write(cpu, '')
            write(gpu, timestamps)
            with self.assertRaisesRegex(ValueError, 'complete native timestamp journal'):
                timing.compare_pipeline({'before': cpu}, {'before': gpu})
            footer = '[at1-gpu-queue] end samples=2\n'
            write(gpu, timestamps + footer, sha='other exe')
            with self.assertRaisesRegex(ValueError, 'very same executable'):
                timing.compare_pipeline({'before': cpu}, {'before': gpu})
            write(gpu, timestamps + footer)
            report = timing.compare_pipeline({'before': cpu}, {'before': gpu})['runs']['before']
            self.assertEqual(report['cpu']['process_cpu_seconds'], .02)
            self.assertEqual(report['gpu']['gpu_queue_ms_per_ee_frame'], 2)
            self.assertEqual(report['gpu']['gpu_submit_p95_ms'], 3)

    def test_motion_comparison_joins_real_present_records_not_submissions(self):
        with tempfile.TemporaryDirectory() as folder:
            directory = Path(folder)
            before, after, output = (directory / n for n in ('before.zip', 'after.zip', 'out.json'))
            frames = ' '.join(timing.ARCHIVED_COLUMNS) + '\n' + ''.join(
                f'{i} 16 3 1 1 100 0 20\n' for i in range(10, 13))
            source = ('[native-source-ack-route] begin\n' + ''.join(
                f'[native-source-ack] frame={i} nanoseconds={ns}\n'
                for i, ns in [(10, 1_000_000), (11, 17_000_000), (12, 33_000_000)]) +
                '[native-source-ack-route] end records=3\n')

            def write(path, records, total):
                with ZipFile(path, 'w') as z:
                    z.writestr('frame-timing.txt', frames)
                    z.writestr('native.log', source + records +
                        f'[motion-output] source=3 admitted=3 refused=0 interior={total} acquire_fallback=0\n' +
                        '[motion-output] certified=3 paired=2 draw_submitted=7 blit_submitted=5\n')

            def compare(*extra, returncode=0):
                result = subprocess.run([sys.executable, str(TOOL), '--before', str(before),
                    '--after', str(after), '--output', str(output), '--range', '10:12',
                    '--source-acks', '--motion-presents', *extra], text=True, capture_output=True, timeout=30)
                self.assertEqual(result.returncode, returncode, result.stderr)
                return json.loads(output.read_text())['ranges']['10:12']

            first = '[motion-output] hz=240 before=10 after=11 slot=1 deadline_ns=5000000 shown_ns=5000000\n'
            second = '[motion-output] hz=240 before=11 after=12 slot=1 deadline_ns=21000000 shown_ns=21000000\n'
            write(before, '', 0)
            write(after, second + first, 2)  # log delivery order is not clock order
            records = compare()['motion_presents']
            b, c = records['before'], records['after']
            self.assertEqual((b['source_hz'], b['distinct_hz'], c['distinct_hz']), (62.5, 62.5, 125.0))
            self.assertEqual((c['motion_presents'], c['p95_ms'], c['one_percent_low_hz']), (2, 12., 1000./12.))
            self.assertEqual(c['p999_ms'], 12)
            cadence = c['source_cadence']
            self.assertEqual((cadence['observed_sources'], cadence['p999_ms']), (3, 16))
            self.assertEqual(c['status'], 'complete')
            self.assertEqual(compare('--require-motion-budget', '125', '12')['motion_budget']['status'], 'passed')
            self.assertEqual(compare('--require-motion-budget', '125', '4', returncode=1)['motion_budget']['status'],
                             'over_budget')
            self.assertEqual(compare('--require-motion-budget', '126', '12', returncode=1)['motion_budget']['status'],
                             'over_budget')

            write(after, first, 2)  # first-eight logging or an incomplete capture
            c = compare()['motion_presents']['after']
            self.assertEqual(compare('--require-motion-budget', '125', '12', returncode=1)['motion_budget']['status'],
                             'incomplete')
            self.assertEqual((c['status'], c['motion_presents'], c['distinct_hz']), ('incomplete', 1, None))
            write(after, first + first, 2)  # duplicate optical pose is not a new timestamp
            self.assertEqual(compare()['motion_presents']['after']['status'], 'invalid')
            write(after, first.replace('shown_ns=5000000', 'shown_ns=18000000'), 1)
            self.assertEqual(compare()['motion_presents']['after']['status'], 'invalid')

    def test_held_composite_accounts_for_its_exact_token_once(self):
        with tempfile.TemporaryDirectory() as folder:
            directory = Path(folder)
            before, after, output = (directory / n for n in ('before.zip', 'after.zip', 'out.json'))
            frames = ' '.join(timing.ARCHIVED_COLUMNS) + '\n' + ''.join(
                f'{i} 16 3 1 1 100 0 20\n' for i in range(10, 13))
            start = 1_000_000
            shown = lambda i: start + i * 1_000_000_000 // 360
            source = [(10, start), (12, shown(12))]
            interiors = ''.join(
                f'[motion-output] hz=360 before=10 after=12 slot={i} deadline_ns={shown(i)} shown_ns={shown(i)}\n'
                for i in range(1, 12))
            held = f'[motion-output] held=11 before=10 after=12 slot=6 deadline_ns={shown(6)} shown_ns={shown(6)}\n'

            def write(path, acknowledgements, records, total):
                journal = '[native-source-ack-route] begin\n' + ''.join(
                    f'[native-source-ack] frame={i} nanoseconds={ns}\n' for i, ns in acknowledgements)
                journal += f'[native-source-ack-route] end records={len(acknowledgements)}\n'
                summary = f'[motion-output] source={len(acknowledgements)} admitted=2 refused=0 interior={total}\n'
                with ZipFile(path, 'w') as z:
                    z.writestr('frame-timing.txt', frames)
                    z.writestr('native.log', journal + records + summary)

            def compare(expected, bounds='10:12', min_rate=360):
                result = subprocess.run([sys.executable, str(TOOL), '--before', str(before), '--after', str(after),
                    '--output', str(output), '--range', bounds, '--source-acks', '--motion-presents',
                    '--require-motion-budget', str(min_rate), '4'], text=True, capture_output=True, timeout=30)
                self.assertEqual(result.returncode, int(expected != 'passed'), result.stderr)
                report = json.loads(output.read_text())['ranges'][bounds]
                self.assertEqual(report['motion_budget']['status'], expected)
                return report['motion_presents']['after']

            write(before, [*source, (11, shown(6))], '', 0)
            write(after, source, held + interiors, 11)  # emission order need not match
            candidate = compare('passed')
            self.assertEqual((candidate['source_presents'], candidate['motion_presents']), (2, 11))
            self.assertEqual((candidate['accounted_source_tokens'], candidate['held_source_receipts']), (3, 1))
            self.assertAlmostEqual(candidate['distinct_hz'], 360., places=4)
            self.assertAlmostEqual(candidate['source_hz'], 30., places=4)
            self.assertAlmostEqual(candidate['p99_ms'], 1000/360, places=4)
            self.assertEqual(compare('passed', '11:12', min_rate=359.9)['motion_presents'], 6)

            write(after, source, interiors, 11)
            self.assertEqual(compare('incomplete')['accounted_source_tokens'], 2)
            for receipt in (held + held, held.replace('held=11', 'held=10'), held.replace('slot=6', 'slot=5'),
                            held.replace(f'shown_ns={shown(6)}', f'shown_ns={shown(6)+1}'),
                            held.replace(f'deadline_ns={shown(6)}', f'deadline_ns={shown(6)-1}')):
                with self.subTest(receipt=receipt):
                    write(after, source, interiors + receipt, 11)
                    self.assertEqual(compare('incomplete')['status'], 'invalid')
            write(after, [*source, (11, shown(6) + 1)], interiors + held, 11)
            self.assertEqual(compare('incomplete')['status'], 'invalid')
            write(after, source[:1], interiors + held, 11)
            self.assertTrue(compare('incomplete')['missing_motion_endpoint_ack'])

    def test_novel_presents_count_drop_gap_and_exclude_repeats(self):
        with tempfile.TemporaryDirectory(prefix='frame-source-acks-') as folder:
            source = Path(folder) / 'probe.zip'
            with ZipFile(source, 'w') as z:
                z.writestr('native.log', '[unrelated] frame=1\n' + ''.join(
                    f'[native-source-ack] frame={frame} nanoseconds={stamp}\r\n'
                    for frame, stamp in [(5, 94_000_000), (1, 1_000_000), (1, 5_000_000),
                                         (2, 17_000_000), (5, 90_000_000), (6, 106_000_000)]))
            parsed = timing.load_source_acks(source)
            report = timing.summarize_source_acks(parsed, 1, 6)
            self.assertEqual((report['intervals'], report['observed_sources'], report['repeated_ack_events']), (3, 4, 2))
            self.assertEqual(report['missing_sources'], [3, 4])
            self.assertEqual((report['median_ms'], report['p99_ms'], report['over_50_ms']), (16, 73, 1))
            self.assertEqual(report['worst_intervals'][0],
                             {'previous': 2, 'next': 5, 'gap_ms': 73, 'unseen_sources': 2})
            self.assertEqual(timing.summarize_source_acks(parsed, 1, 1)['worst_intervals'], [])
            self.assertTrue(report['both_endpoints_covered'])
            self.assertFalse(timing.summarize_source_acks(parsed, 1, 7)['both_endpoints_covered'])
            with self.assertRaisesRegex(ValueError, 'nonmonotonic novel'):
                timing.summarize_source_acks([(5, 1), (3, 2)], 1, 6)

    def test_long_pause_thresholds_distinguish_exact_boundaries(self):
        report = timing.summarize_source_acks(
            [(1, 1_000_000), (2, 26_000_000), (3, 59_000_000), (4, 93_000_000)], 1, 4)
        self.assertEqual((report['over_25_ms'], report['at_least_33_ms'], report['p999_ms']), (2, 2, 34))

    def test_app_budget_is_strict_and_rejects_partial_evidence(self):
        cases = [
            ([(10, 1), (11, 20_000_001), (12, 40_000_001)], 12, 'passed'),
            ([(10, 1), (11, 20_020_301), (12, 38_000_001)], 12, 'over_budget'),
            ([(10, 1), (12, 20_000_001), (13, 40_000_001)], 13, 'incomplete'),
            ([(10, 1)], 10, 'incomplete'),
        ]
        for events, last, status in cases:
            with self.subTest(status=status, last=last):
                result = timing.app_budget(timing.summarize_source_acks(events, 10, last))
                self.assertEqual(result['status'], status)
                self.assertEqual((result['median_limit_ms'], result['p99_limit_ms']), (25, 20))

    def test_zero_spike_gate_rejects_a_single_outlier_even_when_p99_passes(self):
        events = [(frame, frame * 16_000_000) for frame in range(1, 102)]
        last, time = events[-1]
        events[-1] = (last, time + 4_000_001)
        report = timing.summarize_source_acks(events, 1, last)
        self.assertEqual(timing.app_budget(report)['status'], 'passed')
        self.assertEqual(timing.app_budget(report, max_gap_ms=20)['status'], 'over_budget')
        self.assertEqual(report['over_20_ms'], 1)
        events[-1] = (last, time + 4_000_000)
        self.assertEqual(timing.app_budget(timing.summarize_source_acks(events, 1, last),
                                           max_gap_ms=20)['status'], 'passed')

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
        self.assertEqual(summary['over_50_ms'], 50)

    def test_default_uses_complete_capture_without_game_specific_offsets(self):
        with tempfile.TemporaryDirectory(prefix='frame-comparison-') as folder:
            directory = Path(folder)
            sources = [directory / name for name in ('before.txt', 'after.txt')]
            for path in sources:
                path.write_text(' '.join(timing.ARCHIVED_COLUMNS) + '\n' + ''.join(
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
            self.assertTrue(data['ranges']['400:404']['same_shapes'])

            sources[1].write_text(sources[1].read_text().replace('400 16.7 3.0 1.0 1.0 100', '400 16.7 3.0 1.0 1.0 99')
                                  .replace('401 16.7 3.0 1.0 1.0 100', '401 16.7 3.0 1.0 1.0 101'))
            subprocess.run(result.args, check=True, capture_output=True, timeout=30)
            changed = json.loads(output.read_text())['ranges']['400:404']
            self.assertEqual(changed['before']['shapes'], changed['after']['shapes'])
            self.assertEqual(changed['frames_with_different_shape_counts'], 2)
            self.assertFalse(changed['same_shapes'])

    def test_required_source_budget_fails_only_on_after_and_keeps_evidence(self):
        with tempfile.TemporaryDirectory(prefix='source-budget-') as folder:
            directory = Path(folder)
            before, after, out = (directory / name for name in ('before.zip', 'after.zip', 'result.json'))
            rows = ' '.join(timing.ARCHIVED_COLUMNS) + '\n' + ''.join(
                f'{frame} 16 3 1 1 100 0 20\n' for frame in range(1, 7))

            def write(path, events):
                with ZipFile(path, 'w') as z:
                    z.writestr('frame-timing.txt', rows)
                    z.writestr('native.log', ''.join(
                        f'[native-source-ack] frame={frame} nanoseconds={ns}\n' for frame, ns in events))

            nominal = [(frame, frame * 16_000_000) for frame in range(1, 7)]
            write(before, nominal[:2] + nominal[3:])  # incomplete control isn't the candidate
            args = [sys.executable, str(TOOL), '--before', str(before), '--after', str(after),
                    '--output', str(out), '--source-acks', '--require-source-budget',
                    '--range', '1:3', '--range', '4:6']
            for expected, events in [
                ('passed', nominal),
                ('over_budget', nominal[:-1] + [(6, 100_000_001)]),
                ('incomplete', nominal[:-1]),
            ]:
                with self.subTest(expected=expected):
                    write(after, events)
                    result = subprocess.run(args, capture_output=True, text=True, timeout=30)
                    self.assertEqual(result.returncode, 0 if expected == 'passed' else 1, result.stderr)
                    data = json.loads(out.read_text())['ranges']
                    self.assertEqual(data['1:3']['app_budget']['before']['status'], 'incomplete')
                    self.assertEqual(data['1:3']['app_budget']['after']['status'], 'passed')
                    self.assertEqual(data['4:6']['app_budget']['after']['status'], expected)
            rejected = subprocess.run(args[:-4], capture_output=True, text=True, timeout=30)
            self.assertEqual(rejected.returncode, 2)
            self.assertIn('explicit --range', rejected.stderr)

    def test_source_p99_requires_a_complete_journal_and_uses_requested_limit(self):
        with tempfile.TemporaryDirectory(prefix='source-p99-') as folder:
            directory = Path(folder)
            before, after, output = (directory / name for name in ('before.zip', 'after.zip', 'result.json'))
            rows = ' '.join(timing.ARCHIVED_COLUMNS) + '\n' + ''.join(
                f'{frame} 16 3 1 1 100 0 20\n' for frame in range(1, 4))

            def write(path, step, *, complete=True, overflow=False, duplicate=False):
                events = [f'[native-source-ack] frame={frame} nanoseconds={frame * step}\n'
                          for frame in range(1, 4)]
                if duplicate:
                    events.append(events[-1])
                log = '[native-source-ack-route] begin\n' + ''.join(events)
                if overflow:
                    log += '[native-source-ack-overflow] dropped=1\n'
                if complete:
                    log += f'[native-source-ack-route] end records={len(events)}\n'
                with ZipFile(path, 'w') as archive:
                    archive.writestr('frame-timing.txt', rows)
                    archive.writestr('native.log', log)

            write(before, 20_000_000)
            args = [sys.executable, str(TOOL), '--before', str(before), '--after', str(after),
                    '--output', str(output), '--source-acks', '--range', '1:3', '--require-source-p99', '16.75']
            for step, details, expected in [
                (16_750_000, {}, 'passed'),
                (16_750_001, {}, 'over_budget'),
                (16_000_000, {'complete': False}, 'incomplete'),
                (16_000_000, {'overflow': True}, 'incomplete'),
                (16_000_000, {'duplicate': True}, 'incomplete'),
            ]:
                with self.subTest(step=step, details=details):
                    write(after, step, **details)
                    result = subprocess.run(args, capture_output=True, text=True, timeout=30)
                    self.assertEqual(result.returncode, 0 if expected == 'passed' else 1, result.stderr)
                    window = json.loads(output.read_text())['ranges']['1:3']
                    self.assertEqual(window['app_budget']['before']['status'], 'over_budget')
                    self.assertEqual(window['app_budget']['after']['status'], expected)
                    self.assertEqual(window['app_budget']['after']['p99_limit_ms'], 16.75)

    def test_mismatched_frame_identities_are_refused_before_output(self):
        with tempfile.TemporaryDirectory(prefix='frame-comparison-') as folder:
            directory = Path(folder)
            sources = [directory / name for name in ('before.txt', 'after.txt')]
            for path, first in zip(sources, (1, 2)):
                path.write_text(' '.join(timing.ARCHIVED_COLUMNS) + f'\n{first} 16 3 1 1 100 0 20\n')
            output = directory / 'result.json'
            result = subprocess.run([sys.executable, str(TOOL), '--before', str(sources[0]),
                                     '--after', str(sources[1]), '--output', str(output)],
                                    text=True, capture_output=True, timeout=30)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('frame identities differ', result.stderr)
            self.assertFalse(output.exists())

    def test_stock_60_gate_checks_throughput_configuration_and_full_source_evidence(self):
        with tempfile.TemporaryDirectory(prefix='stock-60-') as folder:
            directory=Path(folder)
            before,after,output=(directory/name for name in ('before.zip','after.zip','result.json'))
            settings={
                'presentation_settings': {'requested_cap':60,'requested_motion_hz':0,'motion_grid_hz':0},
                'interpolation_hz': {'planned':0},'speed_limiter':'enabled',
                'audio_output': {'requested':'normal','driver':'wasapi'},
                'hd_disabled':True,'resource_pack':None,'renderer':'native','exit_code':0,
                'gpu_backend': {'actual':'Vulkan'},
                'surface_presentation': {'actual_mode':'FIFO','actual_latency_hint':2},
                'language':'japanese',
            }
            count=timing.STOCK_MIN_INTERVALS+1

            def write(path,step=16_666_666,*,updates=None,raster=100,missing=None,receipt=True):
                report=settings|dict(updates or {})
                log=f'[video] native PC scene: render {raster}%, fitted 1920x1080, raster target 1920x1080\n'
                events=[f'[native-source-ack] frame={i} nanoseconds={i*step}\n'
                        for i in range(1,count+1) if i!=missing]
                log+='[native-source-ack-route] begin\n'+''.join(events)
                log+=f'[native-source-ack-route] end records={len(events)}\n'
                rows=' '.join(timing.ARCHIVED_COLUMNS)+'\n'+''.join(
                    f'{i} 16.666 3 1 1 100 0 90\n' for i in range(1,count+1))
                with ZipFile(path,'w') as archive:
                    archive.writestr('frame-timing.txt',rows)
                    archive.writestr('native.log',log)
                    if receipt:
                        archive.writestr('public-probe.json',json.dumps(report))

            def compare(expected,last=None):
                result=subprocess.run([sys.executable,str(TOOL),'--before',str(before),'--after',str(after),
                    '--output',str(output),'--source-acks','--range',f'1:{last or count}','--require-stock-60'],
                    capture_output=True,text=True,timeout=30)
                self.assertEqual(result.returncode,int(expected!='passed'),result.stderr)
                window=json.loads(output.read_text())['ranges'][f'1:{last or count}']
                self.assertEqual(window['stock_budget']['status'],expected)
                return window

            write(before)
            write(after)
            self.assertGreaterEqual(compare('passed')['source_acks']['after']['source_hz'],60)
            # Smooth but too slow: p99 alone would accept 59.74 original sources/s.
            write(after,16_740_000)
            window=compare('over_budget')
            self.assertEqual(window['app_budget']['after']['status'],'passed')
            write(after,16_750_001)
            compare('over_budget')
            for details in (
                {'receipt':False},{'missing':500},{'raster':75},
                {'updates': {'interpolation_hz': {'planned':240}}},
                {'updates': {'hd_disabled':False}},
                {'updates': {'capture': {'path':'frame.png'}}},
                {'updates': {'audio_output': {'requested':'dummy','driver':'dummy'}}},
                {'updates': {'gpu_backend': {'actual':'DX12'}}},
            ):
                with self.subTest(details=details):
                    write(after,**details)
                    compare('incomplete')
            write(after)
            compare('incomplete',last=100)


class ExactQhdEvidence(unittest.TestCase):
    def test_exact_target_and_capture_provenance(self):
        with tempfile.TemporaryDirectory(prefix='qhd-proof-') as folder:
            path=Path(folder)/'probe.zip'
            adapter='[gpu] Vulkan: AMD Radeon RX 6800 XT (RADV NAVI21)'
            raster='[video] native PC scene: render 100%, fitted 2560x1440, raster target 2560x1440'
            run={'adapter': adapter, 'route': {'boot_manifest_sha256': 'a'*64, 'inputs': ['10:1:up'],
                        'viewport': [2560,1440,100,'1','0'], 'skip_opening': '1'},
                 'qa_card_seed_sha256': 'b'*64, 'runner_sha256': 'c'*64, 'launcher_sha256': 'c'*64,
                 'requested_frames': 2000, 'observed_frames': 2000, 'renderer': 'native', 'exit_code': 0,
                 'speed_limiter': 'enabled', 'hd_disabled': True, 'resource_pack': None,
                 'language': 'japanese', 'gpu_backend': {'actual':'vulkan'},
                 'surface_presentation': {'actual_mode':'Immediate','actual_latency_hint':'2'}}
            text=adapter+'\n'+raster+'\n'
            settings, reasons=timing.exact_qhd_settings(run,text)
            self.assertEqual(reasons,[])
            self.assertTrue(timing.exact_qhd_settings(run,text.replace('100%','125%'))[1])
            self.assertTrue(timing.exact_qhd_settings(run,text.replace('RX 6800 XT','llvmpipe'))[1])
            receipt={'settings': {'qhd': settings},'exe_sha256': run['runner_sha256']}
            witness={'left': 150,'right': 151,'format':'at1-motion-witness-v1',
                     'stage':'native-scene-before-window-hud','presented': True,
                     'width':2560,'height':1440,'numerator':1,'denominator':4,
                     'rgb_sha256': {f'motion-{kind}.ppm': char*64
                                    for kind,char in zip(('left','middle','right'),'def')}}
            motion=run|{'motion_witness':witness,'interpolation_hz':{'planned':240},
                        'presentation_settings':{'requested_motion_hz':240}}
            def write(report, image=False):
                with ZipFile(path,'w') as archive:
                    archive.writestr('public-probe.json',json.dumps(report))
                    archive.writestr('native.log',text)
                    if image:
                        archive.writestr('present_00150.png',
                            b'\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR'+
                            (2560).to_bytes(4,'big')+(1440).to_bytes(4,'big'))
            write(motion)
            self.assertEqual(timing.qhd_capture_evidence(path,receipt,[(100,200)],motion=True)['status'],'complete')
            write(motion|{'runner_sha256':'d'*64,'launcher_sha256':'d'*64})
            self.assertEqual(timing.qhd_capture_evidence(path,receipt,[(100,200)],motion=True)['status'],'incomplete')
            write(motion|{'route':run['route']|{'inputs':['different']}})
            self.assertEqual(timing.qhd_capture_evidence(path,receipt,[(100,200)],motion=True)['status'],'incomplete')
            write(motion|{'motion_witness':witness|{'right':300}})
            self.assertEqual(timing.qhd_capture_evidence(path,receipt,[(100,200)],motion=True)['status'],'incomplete')
            visual=run|{'interpolation_hz':{'planned':0},'presentation_settings':{'requested_motion_hz':0},
                        'presented_frames':[{'source_frame':150,'size':[2560,1440],
                                              'source_size':[2560,1440],'file':'present_00150.png'}]}
            write(visual,True)
            self.assertEqual(timing.qhd_capture_evidence(path,receipt,[(100,200)],motion=False)['status'],'complete')
            write(visual)
            self.assertEqual(timing.qhd_capture_evidence(path,receipt,[(100,200)],motion=False)['status'],'incomplete')


class StrictSourceAckRoute(unittest.TestCase):
    def setUp(self):
        folder = self.enterContext(tempfile.TemporaryDirectory(prefix='source-ack-route-'))
        self.before, self.after, self.output = (Path(folder) / name for name in
                                               ('before.zip', 'after.zip', 'route.json'))
        self.epoch = 900_000_000_000_000_000
        self.nominal = [(frame, self.epoch + frame * 16_000_000) for frame in range(8, 14)]
        self.write(self.before, self.nominal[:2])  # a partial control must not veto the candidate
        self.args = [sys.executable, str(TOOL), '--before', str(self.before), '--after', str(self.after),
                     '--output', str(self.output), '--source-acks']
        self.strict = ['--strict-18ms', '--route-range', '8:13']

    @staticmethod
    def write(path, events, *, extra_log='', last_ee=17, journal='complete'):
        rows = ' '.join(timing.ARCHIVED_COLUMNS) + '\n' + ''.join(
            f'{frame} 16 3 1 1 100 0 20\n' for frame in range(2, last_ee + 1))
        log = ''.join(f'[native-source-ack] frame={frame} nanoseconds={ns}\r\n' for frame, ns in events)
        if journal != 'absent':
            log = '[native-source-ack-route] begin\r\n' + log + extra_log
            if journal != 'open':
                log += f'[native-source-ack-route] end records={len(events) + (journal == "invalid")}\r\n'
        with ZipFile(path, 'w') as z:
            z.writestr('frame-timing.txt', rows)
            z.writestr('native.log', log)

    def run_tool(self, args):
        return subprocess.run(args, capture_output=True, text=True, timeout=30)

    def test_exact_limit_fails_even_at_a_boundary_between_two_old_windows(self):
        for gap in (17_999_999, 18_000_000, 18_000_001):
            with self.subTest(gap_ns=gap):
                events = [(frame, time + (gap - 16_000_000 if frame >= 11 else 0))
                          for frame, time in self.nominal]
                # Route endpoints are declared; don't demand a startup ACK or
                # include the four trailing EE ticks used to deliver the last ACK.
                self.write(self.after, list(reversed(events)))
                old = self.run_tool(self.args + ['--strict-20ms', '--range', '8:10', '--range', '11:13'])
                self.assertEqual(old.returncode, 0, old.stderr)
                result = self.run_tool(self.args + self.strict)
                bad = gap >= 18_000_000
                self.assertEqual(result.returncode, int(bad), result.stderr)
                route = json.loads(self.output.read_text())['source_ack_route']
                report = route['after']
                self.assertEqual(route['before']['status'], 'incomplete')
                self.assertEqual(report['status'], 'over_budget' if bad else 'passed')
                self.assertEqual((route['first_expected'], route['last_expected']), (8, 13))
                self.assertEqual((report['observed_sources'], report['intervals']), (6, 5))
                self.assertEqual((report['max_ns'], report['at_or_over_limit_intervals']), (gap, int(bad)))
                self.assertEqual(report['worst_intervals'][0]['previous'], 10)
                self.assertEqual(report['worst_intervals'][0]['next'], 11)

    def test_custom_route_budget_is_exclusive_at_one_nanosecond(self):
        for gap in (18_999_999, 19_000_000):
            events = [(frame, ns + (gap - 16_000_000 if frame >= 11 else 0)) for frame, ns in self.nominal]
            self.write(self.after, events)
            result = self.run_tool(self.args + ['--strict-route-ms', '19', '--route-range', '8:13'])
            self.assertEqual(result.returncode, int(gap >= 19_000_000), result.stderr)
            self.assertEqual(json.loads(self.output.read_text())['source_ack_route']['exclusive_limit_ns'], 19_000_000)

    def test_missing_or_duplicate_sources_and_overflow_are_incomplete(self):
        duplicate = (10, dict(self.nominal)[10] + 8_000_000)
        cases = [
            ('leading gap', self.nominal[1:], '', 1, [8], 0, 16_000_000),
            ('internal gap', self.nominal[:2] + self.nominal[3:], '', 1, [10], 0, 32_000_000),
            ('trailing gap', self.nominal[:-1], '', 1, [13], 0, 16_000_000),
            ('repeat', self.nominal + [duplicate], '', 0, [], 1, 16_000_000),
            ('overflow', self.nominal, '[native-source-ack-overflow]\n',
             0, [], 0, 16_000_000),
            ('no ACKs', [], '', 6, list(range(8, 14)), 0, None),
        ]
        for name, events, extra, missing, sample, repeats, max_ns in cases:
            with self.subTest(name=name):
                self.write(self.after, events, extra_log=extra)
                result = self.run_tool(self.args + self.strict)
                self.assertEqual(result.returncode, 1, result.stderr)
                report = json.loads(self.output.read_text())['source_ack_route']['after']
                self.assertEqual(report['status'], 'incomplete')
                self.assertEqual(report['missing_source_count'], missing)
                self.assertEqual(report['missing_sources_sample'], sample)
                self.assertEqual(report['repeated_ack_events'], repeats)
                self.assertEqual(report['intervals'], max(0, 5 - missing))
                self.assertEqual(report['max_ns'], max_ns)
                self.assertEqual(report['trace_overflow'], name == 'overflow')

    def test_even_perfect_intervals_need_a_complete_route_journal(self):
        for journal in ('absent', 'open', 'invalid'):
            with self.subTest(journal=journal):
                self.write(self.after, self.nominal, journal=journal)
                result = self.run_tool(self.args + self.strict)
                self.assertEqual(result.returncode, 1, result.stderr)
                report = json.loads(self.output.read_text())['source_ack_route']['after']
                self.assertEqual(report['status'], 'incomplete')
                self.assertEqual(report['trace_journal'], journal)
                self.assertEqual(report['missing_source_count'], 0)
                self.assertEqual(report['at_or_over_limit_intervals'], 0)

    def test_diagnostics_for_sparse_route_are_bounded(self):
        for path in (self.before, self.after):
            self.write(path, [(100, self.epoch)], last_ee=200)
        result = self.run_tool(self.args + ['--strict-18ms', '--route-range', '8:196'])
        self.assertEqual(result.returncode, 1, result.stderr)
        report = json.loads(self.output.read_text())['source_ack_route']['after']
        self.assertEqual(report['missing_source_count'], 188)
        self.assertTrue(report['missing_sources_sample'])
        self.assertLessEqual(len(report['missing_sources_sample']), 10)
        self.assertLessEqual(len(report['worst_intervals']), 5)

    def test_shorter_control_capture_does_not_exclude_candidate_route_end(self):
        self.write(self.before, self.nominal[:2], last_ee=13)
        self.write(self.after, self.nominal + [(14, self.epoch + 3_000_000_000)])
        result = self.run_tool(self.args + self.strict)
        self.assertEqual(result.returncode, 0, result.stderr)
        data = json.loads(self.output.read_text())
        self.assertEqual(data['ranges']['8:13']['after']['last_frame'], 13)
        self.assertEqual(data['source_ack_route']['after']['last_observed'], 13)

    def test_route_phases_use_exact_overlap_not_context_frame_or_summed_drain(self):
        events = [(frame, time + (19_000_000 if frame>=11 else 0))
                  for frame,time in self.nominal]
        start = dict(events)[10]
        def phase(name, lo, hi, context=300):
            return (f'[route-step] phase={name} route=worker frame={context} commands=3 queued=1 '
                    f'begin={start+lo*1_000_000} end={start+hi*1_000_000}\n')
        # Drain clips to the gap start, finish nests inside drain, Present
        # extends it; a step ending exactly at the gap start doesn't overlap.
        log = phase('present',20,46) + phase('finish',4,12) + phase('drain',-4,23)
        log += phase('past',-5,0) + '[route-steps] records=4 dropped=0\n'
        self.write(self.after,events,extra_log=log)
        result = self.run_tool(self.args + self.strict + ['--route-phases'])
        self.assertEqual(result.returncode,1,result.stderr)  # still judged by the ACK budget
        route = json.loads(self.output.read_text())['source_ack_route']
        self.assertEqual(route['before']['phase_journal']['status'],'absent')
        self.assertNotIn('recorded_phase_coverage_ns',route['before']['worst_intervals'][0])
        self.assertEqual(route['after']['phase_journal']['status'],'complete')
        gap = route['after']['worst_intervals'][0]
        self.assertEqual((gap['previous'],gap['next'],gap['recorded_phase_coverage_ns']),(10,11,35_000_000))
        self.assertEqual(gap['phase_overlap_count'],3)
        self.assertEqual([(p['phase'],p['overlap_ns']) for p in gap['largest_phase_overlaps']],
                         [('drain',23_000_000),('present',15_000_000),('finish',8_000_000)])
        self.assertTrue(all(p['context_frame']==300 for p in gap['largest_phase_overlaps']))

    def test_route_phase_incomplete_journal_is_not_complete_evidence(self):
        for trailer, status in [('', 'partial'),
                                ('[route-steps] records=1 dropped=4\n','truncated'),
                                ('[route-steps] records=2 dropped=0\n','invalid')]:
            with self.subTest(status=status):
                self.write(self.after,self.nominal,extra_log=
                    '[route-step] phase=finish route=worker frame=11 commands=3 queued=1 begin=17 end=20\n'
                    +trailer)
                result=self.run_tool(self.args+self.strict+['--route-phases'])
                self.assertEqual(result.returncode,0,result.stderr)
                report=json.loads(self.output.read_text())['source_ack_route']['after']
                self.assertEqual(report['phase_journal']['status'],status)

    def test_requires_one_explicit_supported_route(self):
        self.write(self.after, self.nominal)
        cases = [
            (self.args[:-1] + self.strict, '--source-acks'),
            (self.args + ['--strict-18ms'], '--route-range'),
            (self.args + self.strict[1:], '--strict-18ms'),
            (self.args + self.strict + ['--route-range', '9:14'], 'exactly one'),
            (self.args + self.strict + ['--range', '8:9'], '--range'),
            (self.args + self.strict + ['--strict-20ms'], '--strict-20ms'),
            (self.args + self.strict[:-1] + ['13:8'], 'FIRST:LAST'),
            (self.args + self.strict[:-1] + ['8:18'], 'endpoints'),
        ]
        for args, message in cases:
            with self.subTest(message=message):
                result = self.run_tool(args)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn(message, result.stderr)
                self.assertFalse(self.output.exists())


if __name__ == '__main__':
    unittest.main()
