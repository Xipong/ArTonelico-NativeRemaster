"""Lightweight navigation/registry regression tests; no SDK, retail data or build."""

from contextlib import redirect_stdout
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import locate


class NavigatorTests(unittest.TestCase):
    def setUp(self):
        self.domains = locate.load_registry(ROOT)

    def test_en_ru_aliases_and_registered_symbol(self):
        for query, expected in (
            ("grass flicker qmap", "geometry"),
            ("мерцание трава", "geometry"),
            ("frame pacing", "presentation"),
            ("LiveSubmissions", "presentation"),
            ("fps", "presentation"),
            ("прозрачность", "render"),
            ("SPU2", "audio"),
            ("point-to-click", "input"),
            ("cluttered no match", None),
        ):
            with self.subTest(query=query):
                found = locate.routes(self.domains, query)
                self.assertEqual(found[0]["id"] if found else None, expected)
        self.assertEqual(locate.routes(self.domains, "frame pacing", symbols_only=True), [])
        self.assertEqual(locate.routes(self.domains, "NativeMotionReplay::record_to")[0]["id"], "motion")

    def test_map_deterministic_and_routes_exist(self):
        mirrors, _ = locate.mirror_maps()
        self.assertEqual(locate.check_registry(ROOT, self.domains, mirrors), [])
        self.assertEqual((ROOT / locate.MAP).read_text(encoding="utf-8"),
                         locate.generate_map(self.domains))

    def test_exact_symbol_prefers_definition_and_distinguishes_copies(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            canonical = "native/owner.cpp"
            mirror = "upstream/runtime/runtime/src/owner.cpp"
            call = "upstream/runtime/runtime/src/call.cpp"
            fixture = "tests/fixtures/capture.cpp"
            vendor = "upstream/runtime/runtime/src/vendor/reference.cpp"
            untracked = "native/untracked.cpp"
            definitions = {
                canonical: "bool needle(int x) { return x > 0; }\n",
                mirror: "bool needle(int x) { return x > 0; }\n",
                call: "void service() { needle(3); }\n",
                fixture: "bool needle(int x) { return x < 0; }\n",
                vendor: "bool needle(int x) { return false; }\n",
            }
            for path, source in definitions.items():
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_text(source, encoding="utf-8")
            subprocess.run(["git", "init", "-q", str(root)], check=True)
            subprocess.run(["git", "-C", str(root), "add", "."], check=True)
            (root / untracked).write_text("bool needle(int x) { return false; }\n", encoding="utf-8")
            with patch.object(locate, "mirror_maps", return_value=({canonical: mirror}, {})):
                default_hits = locate.symbol_hits(root, [], "needle")
                hits = locate.symbol_hits(root, [], "needle", include_mirrors=True)
            self.assertEqual(default_hits[0][:3], (True, "production", canonical))
            self.assertFalse(any(hit[2] == mirror for hit in default_hits))
            self.assertEqual(hits[0][:3], (True, "production", canonical))
            self.assertTrue(any(hit[1] == "runtime mirror → " + canonical and hit[2] == mirror for hit in hits))
            self.assertTrue(any(hit[1] == "fixture" and hit[2] == fixture for hit in hits))
            self.assertTrue(any(hit[1] == "production" and hit[2] == call for hit in hits))
            self.assertFalse(any(hit[2] in (vendor, untracked) for hit in hits))
            self.assertFalse(any(hit[2] == call and hit[0] for hit in hits))

    def test_embedded_fragment_is_opt_in_but_composed_owner_remains(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            source = "native/fragment.wgsl"
            target = "upstream/runtime/runtime/src/composed.wgsl"
            fragment = "fn needle() {}\n"
            for path, text in ((source, fragment), (target, fragment + "fn caller() { needle(); }\n")):
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_text(text, encoding="utf-8")
            with patch.object(locate, "mirror_maps", return_value=({}, {source: target})):
                default_hits = locate.symbol_hits(root, [], "needle")
                all_hits = locate.symbol_hits(root, [], "needle", include_mirrors=True)
            self.assertTrue(any(hit[2] == source and hit[0] for hit in default_hits))
            self.assertTrue(any(hit[2] == target and hit[3] == 2 for hit in default_hits))
            self.assertFalse(any(hit[2] == target and hit[3] == 1 for hit in default_hits))
            self.assertTrue(any(hit[1] == "embedded fragment → " + source for hit in all_hits))

    def test_missing_symbol_duplicate_and_mirror_owner_are_errors(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for path in ("native/current.cpp", "runtime/copy.cpp", "docs/contract.md", "tests/test_current.py"):
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_text("bool actual() { return true; }\n", encoding="utf-8")
            route = {
                "id": "broken",
                "label": "Broken",
                "aliases": ["frame pacing", "frame-pacing"],
                "owners": [{"path": "native/current.cpp", "symbols": ["missing"]},
                           {"path": "runtime/copy.cpp"},
                           {"path": "native/current.cpp"}],
                "adapters": [],
                "consumers": [],
                "contracts": ["docs/contract.md"],
                "tests": ["tests/test_missing.py"],
            }
            errors = "\n".join(locate.check_registry(root, [route], {"native/current.cpp": "runtime/copy.cpp"}))
            for message in ("duplicate or empty aliases", "missing symbol", "is a mirror",
                            "duplicate route", "missing tests file"):
                self.assertIn(message, errors)

    def test_tests_only_and_mirror_display(self):
        route = locate.routes(self.domains, "presentation")[0]
        capture = io.StringIO()
        with redirect_stdout(capture):
            locate.show_route(route, {}, {}, tests_only=True)
        self.assertIn("Tests: tests/test_gpu_present_ack.py", capture.getvalue())
        self.assertNotIn("Owner:", capture.getvalue())

        route = locate.routes(self.domains, "geometry")[0]
        capture = io.StringIO()
        with redirect_stdout(capture):
            locate.show_route(route, {"native/at1_scene_lists.hpp": "some/runtime/path"}, {})
        self.assertNotIn("some/runtime/path", capture.getvalue())
        capture = io.StringIO()
        with redirect_stdout(capture):
            locate.show_route(route, {"native/at1_scene_lists.hpp": "some/runtime/path"}, {}, include_mirrors=True)
        self.assertIn("Runtime mirror (do not edit): some/runtime/path", capture.getvalue())


if __name__ == "__main__":
    unittest.main()
