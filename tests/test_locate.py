"""Lightweight navigation/registry regression tests; no SDK, retail data or build."""

from contextlib import redirect_stdout
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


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
            ("мерцает худ", "ui"),
            ("рамка диалога", "portraits"),
            ("point-to-click", "input"),
            ("cluttered no match", None),
        ):
            with self.subTest(query=query):
                found = locate.routes(self.domains, query)
                self.assertEqual(found[0]["id"] if found else None, expected)
        self.assertEqual(locate.routes(self.domains, "frame pacing", symbols_only=True), [])
        self.assertEqual(locate.routes(self.domains, "OrderedSceneFrame::record_to")[0]["id"], "motion")

    def test_list_and_reverse_path_cli(self):
        for command in ([], ["--list"]):
            with self.subTest(command=command):
                capture = io.StringIO()
                with redirect_stdout(capture):
                    self.assertEqual(locate.main(command), 0)
                self.assertIn("portraits", capture.getvalue())
        capture = io.StringIO()
        with redirect_stdout(capture):
            self.assertEqual(locate.main(["--path", "native/at1_dialogue_scene.hpp"]), 0)
        self.assertIn("Owner: native/at1_dialogue_scene.hpp", capture.getvalue())

    def test_reverse_path_combines_roles_and_respects_directory_boundary(self):
        patterns = [
            ("native/at1_dialogue_scene.hpp", "portraits", "owners"),
            ("./tests/ui", "portraits", "tests"),
            (ROOT / "docs/rendering/widescreen/native-window-hud.md", "ui", "contracts"),
            ("upstream/runtime/recomp/main.cpp", "runtime", "owners"),
        ]
        for path, expected_domain, expected_role in patterns:
            with self.subTest(path=path):
                matches = list(locate.path_routes(ROOT, self.domains, path))
                self.assertTrue(any(domain["id"] == expected_domain and
                                    expected_role in [role for role, _ in entries]
                                    for domain, entries in matches))
        self.assertEqual(list(locate.path_routes(ROOT, self.domains, "tests/ui-extra")), [])
        with self.assertRaises(ValueError):
            list(locate.path_routes(ROOT, self.domains, "../outside"))

    def test_map_deterministic_and_routes_exist(self):
        self.assertEqual(locate.check_registry(ROOT, self.domains), [])
        self.assertEqual((ROOT / locate.MAP).read_text(encoding="utf-8"),
                         locate.generate_map(self.domains))

    def test_exact_symbol_prefers_definition_over_calls_and_fixtures(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            canonical = "native/owner.cpp"
            call = "upstream/runtime/runtime/src/call.cpp"
            fixture = "tests/fixtures/capture.cpp"
            vendor = "upstream/runtime/runtime/src/vendor/reference.cpp"
            untracked = "native/untracked.cpp"
            definitions = {
                canonical: "bool needle(int x) { return x > 0; }\n",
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
            hits = locate.symbol_hits(root, [], "needle")
            self.assertEqual(hits[0][:3], (True, "production", canonical))
            self.assertTrue(any(hit[1] == "fixture" and hit[2] == fixture for hit in hits))
            self.assertTrue(any(hit[1] == "production" and hit[2] == call for hit in hits))
            self.assertFalse(any(hit[2] in (vendor, untracked) for hit in hits))
            self.assertFalse(any(hit[2] == call and hit[0] for hit in hits))

    def test_shader_definition_and_call_are_distinct(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            target = "upstream/runtime/runtime/src/composed.wgsl"
            (root / target).parent.mkdir(parents=True, exist_ok=True)
            (root / target).write_text("fn needle() {}\nfn caller() { needle(); }\n", encoding="utf-8")
            hits = locate.symbol_hits(root, [], "needle")
            self.assertIn((True, "production", target, 1, "fn needle() {}"), hits)
            self.assertIn((False, "production", target, 2, "fn caller() { needle(); }"), hits)

    def test_registered_qualified_definition_ignores_unqualified_homonym(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            canonical = "native/owner.hpp"
            homonym = "native/homonym.cpp"
            (root / "native").mkdir()
            (root / canonical).write_text(
                "struct Clock {\n    bool needle() { return true; }\n};\n", encoding="utf-8")
            (root / homonym).write_text("bool needle() { return false; }\n", encoding="utf-8")
            route = {"id": "clock", "label": "Clock", "aliases": [], "adapters": [],
                     "consumers": [], "tests": [],
                     "owners": [{"path": canonical, "symbols": ["Clock::needle"]}]}
            hits = locate.symbol_hits(root, [route], "Clock::needle")
            self.assertEqual([hit[:4] for hit in hits], [(True, "production", canonical, 2)])

    def test_missing_symbol_and_duplicate_routes_are_errors(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for path in ("native/current.cpp", "docs/contract.md", "tests/test_current.py"):
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_text("bool actual() { return true; }\n", encoding="utf-8")
            route = {
                "id": "broken",
                "label": "Broken",
                "aliases": ["frame pacing", "frame-pacing"],
                "owners": [{"path": "native/current.cpp", "symbols": ["missing"]},
                           {"path": "native/current.cpp"}],
                "adapters": [],
                "consumers": [],
                "contracts": ["docs/contract.md"],
                "tests": ["tests/test_missing.py"],
            }
            errors = "\n".join(locate.check_registry(root, [route]))
            for message in ("duplicate or empty aliases", "missing symbol",
                            "duplicate route", "missing tests file"):
                self.assertIn(message, errors)

    def test_tests_only_display(self):
        route = locate.routes(self.domains, "presentation")[0]
        capture = io.StringIO()
        with redirect_stdout(capture):
            locate.show_route(route, tests_only=True)
        test_routes = next(line for line in capture.getvalue().splitlines() if line.startswith("Tests: "))
        self.assertIn("tests/rendering/presentation/test_gpu_present_ack.py", test_routes[7:].split(", "))
        self.assertNotIn("Owner:", capture.getvalue())

    def test_symbol_definition_precedes_general_owner_routes(self):
        for command in (["--symbol", "OrderedSceneFrame"], ["OrderedSceneFrame"]):
            with self.subTest(command=command):
                capture = io.StringIO()
                with redirect_stdout(capture):
                    self.assertEqual(locate.main(command), 0)
                lines = capture.getvalue().splitlines()
                self.assertIn("definition candidate [production]", lines[1])
                self.assertIn("/gpu/hwdraw.cpp:", lines[1])
                self.assertIn("Tests:", capture.getvalue())



if __name__ == "__main__":
    unittest.main()
