import csv
import json
import subprocess
import sys
import tempfile
import io
from pathlib import Path
import unittest

TOOL = Path(__file__).resolve().parents[3] / 'tools/compare_source_scanout.py'
class CompareSourceScanout(unittest.TestCase):
    def setUp(self):
        self.origin = 10**16  # raw QPC must not round to a binary float
        self.capture = (f'[native-source-capture] pid=42 swapchain=0xAB qpc_hz=1000000 '
                        f'begin_qpc={self.origin} end_qpc={self.origin + 120001} '
                        'initial_source=100 etw_lost=0\n')
        self.rows = [(1, '1'), (4001, '1'), (12001, 'NA'), (18001, '1'),
                     (72001, '1'), (76001, '1'), (112001, '1')]
        self.frames = [100, 101, 102, 0, 103, 103, 104]
        self.log = ('unrelated\r\n[native-source-ack] frame=101 nanoseconds=98765\r\n'
                    '[at1-tail] kind=present frame=101 a=0 b=0 begin=100 end=200\n' + self.capture
                    + ''.join(f'[native-source-present] present_qpc={self.origin + q} frame={f}\n'
                              for (q, _), f in zip(self.rows, self.frames))
                    + f'[native-source-dropped] present_qpc={self.origin + 12001}\n')
        self.physical = '[native-source-output] target=display-1\n' + ''.join(
            f'[native-source-scanout] present_qpc={self.origin + q} scanout_qpc={self.origin + q + offset}\n'
            for (q, _), offset in zip(self.rows, [1001, 1010, 0, 1001, 1030, 1007, 1005]) if offset)

    def analyze(self, log=None, rows=None, qpc_column='TimeInQPC', legacy=False):
        body = io.StringIO()
        w = csv.writer(body)
        latency = 'msUntilDisplayed' if legacy else 'MsUntilDisplayed'
        w.writerow(['Application', 'ProcessID', 'SwapChainAddress', qpc_column, latency,
                    'CPUStartQPC' if qpc_column != 'CPUStartQPC' else 'SyncInterval']
                   + (['Dropped'] if legacy else []))
        for q, ms in reversed(rows if rows is not None else self.rows):
            w.writerow(['AT1.exe', 42, '0xab', self.origin + q, ms, 71]
                       + ([int(ms == '0')] if legacy else []))
        w.writerow(['AT1.exe', 43, '0xAB', self.origin + 1, '9', 71] + ([0] if legacy else []))
        w.writerow(['AT1.exe', 42, '0xBB', self.origin + 1, '7', 71] + ([0] if legacy else []))
        with tempfile.TemporaryDirectory() as directory:
            csv_path, log_path = Path(directory) / 'presents.csv', Path(directory) / 'native.log'
            csv_path.write_text(body.getvalue(), encoding='utf-8')
            log_path.write_text(self.log if log is None else log, encoding='utf-8')
            proc = subprocess.run(
                [sys.executable, TOOL, '--presents', csv_path, '--native-log', log_path,
                 '--pid', '42', '--swapchain', '0xab'],
                capture_output=True, text=True, timeout=15)
            report = json.loads(proc.stdout)
            self.assertEqual(proc.returncode, 2 if report['status'] in
                             {'invalid_evidence', 'insufficient_evidence'} else 0, proc.stderr)
            return report

    def test_exact_chain_excludes_held_repeats_and_midpoints_but_keeps_drop_gap(self):
        report = self.analyze(self.log + self.physical)
        self.assertEqual(report['status'], 'physical_scanout')
        self.assertEqual(report['source_ack_events'], 1)
        self.assertEqual(report['dropped_presents'], 1)
        self.assertEqual(report['source_ids_not_displayed_in_slice'], [102])
        screen = report['physical_scanout']
        self.assertEqual((screen['unique_sources'], screen['repeat_presents'], screen['other_presents']), (3, 2, 1))
        self.assertEqual((screen['intervals'], screen['over_20_ms'], screen['over_50_ms']), (2, 2, 1))
        self.assertAlmostEqual(screen['p50_ms'], 53.9975)
        self.assertAlmostEqual(screen['p99_ms'], 68.02)
        self.assertAlmostEqual(report['presentmon_display']['p99_ms'], 68)

    def test_presentmon_v1_retains_drops_but_is_not_physical_proof(self):
        rows = [(q, '0' if ms == 'NA' else ms) for q, ms in self.rows]
        report = self.analyze(self.log.rsplit('[native-source-dropped]', 1)[0], rows, 'QPCTime', True)
        self.assertEqual(report['status'], 'presentmon_display_only')
        self.assertEqual(report['dropped_presents'], 1)
        self.assertIsNone(report['physical_scanout'])
        self.assertEqual(report['presentmon_display']['intervals'], 2)

    def test_private_desktop_absence_is_not_a_timing_failure_even_without_qpc(self):
        report = self.analyze('[native-source-ack] frame=101 nanoseconds=123\n',
                              [(1, 'NA'), (2, 'NA')], 'TimeInDateTime')
        self.assertEqual(report['status'], 'no_display_events')
        self.assertEqual(report['presentmon_rows'], 2)
        self.assertEqual(report['source_ack_events'], 1)
        self.assertIn('missing_exact_present_qpc', report['blockers'])
        self.assertIsNone(report['physical_scanout'])

    def test_cpu_start_is_not_dxgi_present_start_and_acks_are_not_bindings(self):
        self.assertIn('missing_exact_present_qpc', self.analyze(qpc_column='CPUStartQPC')['blockers'])
        report = self.analyze('[native-source-ack] frame=101 nanoseconds=123\n')
        self.assertEqual(report['status'], 'insufficient_evidence')
        self.assertIn('missing_source_capture', report['blockers'])

    def test_unresolved_drops_and_missing_present_do_not_emit_partial_percentiles(self):
        for report, reason in (
            (self.analyze(self.log.rsplit('[native-source-dropped]', 1)[0]), 'unresolved_display_outcomes'),
            (self.analyze(rows=self.rows[:2] + self.rows[3:]), 'source_present_keys_differ'),
            (self.analyze(rows=self.rows + [(12002, '3')]), 'source_present_keys_differ'),
            (self.analyze(rows=self.rows + [(-1, '5')]), 'outside_present_crosses_display_boundary'),
            (self.analyze(self.log.replace('etw_lost=0', 'etw_lost=1')), 'etw_loss'),
        ):
            self.assertEqual(report['status'], 'insufficient_evidence')
            self.assertIn(reason, report['blockers'])
            self.assertIsNone(report['presentmon_display'])
            self.assertIsNone(report['physical_scanout'])

    def test_duplicate_exact_keys_and_unattributed_physical_witness_fail_closed(self):
        rejected = self.analyze(rows=self.rows + [self.rows[0]])
        self.assertEqual(rejected['status'], 'invalid_evidence')
        self.assertRegex(rejected['error'], 'duplicate.*present')
        report = self.analyze(self.log + self.physical.rsplit('[native-source-scanout]', 1)[0])
        self.assertIn('scanout_present_keys_differ', report['blockers'])
        self.assertIsNone(report['physical_scanout'])

    def test_duplicate_outside_capture_cannot_hide_crossing_display(self):
        for duplicate in ('1','NA','5'):
            report=self.analyze(rows=self.rows+[(-1,'5'),(-1,duplicate)])
            self.assertEqual(report['status'],'invalid_evidence')
            self.assertRegex(report['error'],'duplicate.*present')

    def bracket(self, start, end, frame, serial, *, success=1, frequency=1000000, pid=42):
        return (f'[native-present-qpc] pid={pid} tid=17 frame={frame} source=999 serial={serial} '
                f'begin={self.origin + start} end={self.origin + end} frequency={frequency} success={success}\n')

    def bracket_log(self, frames):
        return (self.capture + f'[native-source-dropped] present_qpc={self.origin + 12001}\n'
                + ''.join(self.bracket(q - 1, q + 1, frame, i)
                          for i, ((q, _), frame) in enumerate(zip(self.rows, frames))))

    def test_brackets_bind_actual_entry_and_allow_first_display_on_retry(self):
        log = self.bracket_log([100, 101, 102, 0, 102, 102, 104])
        log += self.bracket(3, 10, 101, 20, success=0)  # no DXGI event reached
        log += self.bracket(1, 120000, 300, 21, pid=43)
        report = self.analyze(log + self.physical)
        self.assertEqual(report['status'], 'physical_scanout')
        self.assertEqual(report['source_ids_not_displayed_in_slice'], [])
        self.assertEqual(report['physical_scanout']['worst_intervals'][0]['to_source'], 102)
        self.assertEqual(report['physical_scanout']['repeat_presents'], 2)

    def test_brackets_reject_overlaps_unmatched_success_frequency_and_partial_window(self):
        log = self.bracket_log(self.frames)
        for added, reason in (
            (self.bracket(4001, 4002, 101, 20), 'ambiguous_present_brackets'),
            (self.bracket(10, 4010, 101, 20), 'ambiguous_present_brackets'),
            (self.bracket(3, 10, 100, 20), 'unmatched_successful_present_bracket'),
            (self.bracket(3, 10, 100, 20, frequency=1000001), 'bracket_qpc_frequency_differs'),
            (self.bracket(-1, 0, 100, 20), 'bracket_crosses_capture_boundary'),
        ):
            with self.subTest(reason=reason):
                report = self.analyze(log + added)
                self.assertIn(reason, report['blockers'])
                self.assertIsNone(report['presentmon_display'])


if __name__ == '__main__':
    unittest.main()
