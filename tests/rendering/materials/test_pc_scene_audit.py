from pathlib import Path

import json
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
TOOL = ROOT / 'tools/summarize_pc_scene_audit.py'


def cli(*args):
    return subprocess.run([sys.executable, TOOL, *args], text=True, capture_output=True, timeout=15)


def summarize(lines, frames):
    with tempfile.TemporaryDirectory() as work:
        trace = Path(work) / 'trace.log'
        trace.write_text('\n'.join(lines), encoding='utf-8')
        result = cli(trace, '--frames', f'{frames[0]},{frames[1]}')
        if result.returncode:
            raise ValueError(result.stderr)
        return json.loads(result.stdout)


def line(n, route="native", reason="current", wide=1, fitted="2560x1440+0,0"):
    return (f"[at1-scene-audit] frame={n} route={route} raster=2560x1440 viewport=2560x1440 "
            f"fitted={fitted} wide_source={wide} detail=0,1,0,0,0,0 reason={reason}\n")


class SceneAuditTest(unittest.TestCase):
    def test_counts_ranges_and_grouping(self):
        partial = summarize([line(2), line(7, "source-import", "movie upload", 0),
                                   line(4, "source-import", "missing image"), line(3, "source-import", "missing image"),
                                   line(9), "[pc-scene] candidate only"], (1, 8))
        self.assertEqual(partial["recorded"], 4)
        self.assertEqual(partial["native"], 1)
        self.assertEqual(partial["source_import"], 3)
        self.assertEqual(partial["missing"], [[1, 1], [5, 6], [8, 8]])
        self.assertEqual(partial["source_imports"][0]["reason"], "missing image")
        self.assertFalse(partial["source_imports"][1]["wide_source"])
        self.assertEqual(partial["native_rasters"], {"2560x1440->2560x1440": 1})
        self.assertEqual(partial["fitted_rects"], {"native": {"2560x1440+0,0": 1}, "source-import": {"2560x1440+0,0": 3}})

    def test_fitted_rect_is_not_the_candidate_viewport(self):
        frames = [line(1, fitted='2558x1439+0,0'),
                  line(2, 'source-import', 'no full clear', fitted='1918x1439+320,0'),
                  line(3, 'source-import', 'no full clear')]
        audit = summarize(frames, (1, 3))
        self.assertEqual(audit["fitted_rects"], {"native": {"2558x1439+0,0": 1}, "source-import": {"1918x1439+320,0": 1, "2560x1440+0,0": 1}})
        self.assertEqual(audit["source_imports"][0]["examples"], [
            {"frame": 2, "detail": "0,1,0,0,0,0", "fitted": "1918x1439+320,0"},
            {"frame": 3, "detail": "0,1,0,0,0,0", "fitted": "2560x1440+0,0"}])
        with self.assertRaises(ValueError):
            summarize([frames[1].replace('+320,0', '+320')], (2, 2))

    def test_strict_native_window_detects_actual_drawable_route_and_extent(self):
        def actual(n):
            return line(n, fitted='2558x1439+0,0').replace('raster=2560x1440', 'raster=3198x1799').replace(
                'viewport=2560x1440 ', 'viewport=2558x1439 ')

        corrections = {
            'good': (actual(1) + actual(2), 0),
            'missing': (actual(1), 1),
            'import even if the reported size matches': (actual(1) + actual(2).replace('route=native', 'route=source-import'), 1),
            'stretched original': (actual(1) + actual(2).replace('fitted=2558x1439+0,0', 'fitted=1918x1439+320,0'), 1),
            'wrong native raster': (actual(1) + actual(2).replace('raster=3198x1799', 'raster=2558x1439'), 1),
            'intentional classic outside the selected window': (actual(1) + actual(2) + line(3, 'source-import', 'movie', 0), 0),
        }
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / 'scene.log'
            for case, (lines, status) in corrections.items():
                with self.subTest(case=case):
                    log.write_text(lines)
                    self.assertEqual(cli(log, '--frames', '1,2',
                                                '--require-native-wide', '3198x1799->2558x1439+0,0').returncode, status)

    def test_join_presented_source_not_nearest_audit_line(self):
        lines = [line(3), line(1),
                 "[present-capture] frame 2: native present rejected; nothing saved",
                 line(2, "source-import", "allocation refused"),
                 "[present-capture] frame 1: saved (2560x1440 drawable, 2560x1440 source)",
                 "[present-capture] frame 4: saved (2560x1440 drawable, 640x448 source)",
                 "[present-capture] frame 5: saved (2560x1440 drawable, 640x448 source)"]
        report = summarize(lines, (1, 4))
        found, uncorrelated = report["saved_drawables"]
        self.assertEqual((found["frame"], found["drawable"], found["selection"]["route"]),
                         (1, "2560x1440", "native"))
        self.assertEqual(uncorrelated, {"frame": 4, "drawable": "2560x1440", "selection": None})
        for extra in (line(1), lines[-3]):
            with self.assertRaises(ValueError):
                summarize(lines + [extra], (1, 4))

    def test_native_draw_and_source_memory_import_are_separate_routes(self):
        trace = [line(1, 'native'), line(2, 'source-import', 'movie upload', wide=0)]
        report = summarize(trace, (1, 2))
        self.assertEqual((report['native'], report['source_import']), (1, 1))
        self.assertEqual(report['source_imports'], [{'wide_source': False, 'reason': 'movie upload', 'count': 1,
            'examples': [{'frame': 2, 'detail': '0,1,0,0,0,0', 'fitted': '2560x1440+0,0'}]}])

    def test_retired_routes_and_missing_fitted_evidence_are_rejected(self):
        for record in (line(1, 'pc'), line(1, 'gs'), line(1).replace('fitted=2560x1440+0,0 ', '')):
            with self.assertRaisesRegex(ValueError, 'malformed audit record'):
                summarize([record], (1, 1))

    def test_invalid_duplicate_utf16(self):
        with self.assertRaises(ValueError):
            summarize([line(3), line(3)], (1, 8))
        with self.assertRaises(ValueError):
            summarize(["[at1-scene-audit] malformed\n"], (1, 8))
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "out.log"
            log.write_text(line(2), encoding="utf-16")
            result = cli(log, '--frames', '2,2')
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(json.loads(result.stdout)['native'], 1)
            for value in ("0,1", "2,1", "1,4097", "1,2junk", "1,18446744073709551616"):
                self.assertNotEqual(cli(log, '--frames', value).returncode, 0)

    def test_only_bracketed_wide_imports_count_as_interruptions(self):
        frames = [line(1), line(2, 'source-import', 'missing image'), line(3),
                  line(4, 'source-import', 'missing owner'), line(5, 'source-import', 'missing image'), line(6),
                  line(7, 'source-import', 'movie', wide=0), line(8),
                  line(9, 'source-import', 'missing owner'), line(11), line(12, 'source-import', 'missing image')]
        audit = summarize(frames, (1, 12))
        self.assertEqual(audit['missing'], [[10, 10]])
        self.assertEqual(audit['wide_route_interruptions'], {
            'count': 2, 'single_frame': 1,
            'examples': [{'first': 2, 'last': 2, 'reasons': ['missing image']},
                         {'first': 4, 'last': 5, 'reasons': ['missing image', 'missing owner']}]})

if __name__ == "__main__":
    unittest.main()
