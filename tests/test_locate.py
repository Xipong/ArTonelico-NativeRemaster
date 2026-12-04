"""Lightweight navigation/registry regression tests; no SDK, retail data or build."""

from contextlib import redirect_stdout
import io
import json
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
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.domains = [{
            "id": "captions", "label": "Caption display",
            "aliases": ["missing caption", "пропали субтитры"],
            "owners": [{"path": "native/display.cpp", "symbols": ["Caption"]}],
            "adapters": [], "consumers": [],
            "contracts": ["docs/captions.md"], "tests": ["tests/captions/"],
        }]
        for path, content in (("native/display.cpp", "struct Caption {};"),
                              ("docs/captions.md", "Fixture contract"),
                              ("tests/captions/test_display.py", "def test_display(): pass")):
            file = self.root / path
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text(content + "\n")
        registry = self.root / locate.REGISTRY
        registry.parent.mkdir(parents=True)
        registry.write_text(json.dumps({"domains": self.domains}))
        self.enterContext(patch.object(locate, "ROOT", self.root))

    def test_en_ru_aliases_and_registered_symbol(self):
        for query in ("missing caption", "пропали субтитры", "Caption"):
            self.assertEqual(locate.routes(self.domains, query), self.domains)
        self.assertEqual(locate.routes(self.domains, "unknown symptom"), [])
        self.assertEqual(locate.routes(self.domains, "missing caption", symbols_only=True), [])

    def test_list_and_reverse_path_cli(self):
        for command in ([], ["--list"]):
            capture = io.StringIO()
            with redirect_stdout(capture):
                self.assertEqual(locate.main(command), 0)
            self.assertIn("Caption display", capture.getvalue())
        capture = io.StringIO()
        with redirect_stdout(capture):
            self.assertEqual(locate.main(["--path", "native/display.cpp"]), 0)
        self.assertIn("Owner: native/display.cpp", capture.getvalue())

    def test_reverse_path_combines_roles_and_respects_directory_boundary(self):
        for path, role in (("native/display.cpp", "owners"),
                           (self.root / "docs/captions.md", "contracts"),
                           ("./tests/captions/test_display.py", "tests")):
            matches = list(locate.path_routes(self.root, self.domains, path))
            self.assertEqual(len(matches), 1)
            self.assertEqual(matches[0][0]["id"], "captions")
            self.assertIn(role, [kind for kind, _ in matches[0][1]])
        self.assertEqual(list(locate.path_routes(self.root, self.domains, "tests/captions-else")), [])
        with self.assertRaises(ValueError):
            list(locate.path_routes(self.root, self.domains, "../outside"))

    def test_map_deterministic_and_routes_exist(self):
        domains = locate.load_registry(ROOT)
        self.assertEqual(locate.check_registry(ROOT, domains), [])
        self.assertEqual((ROOT / locate.MAP).read_text(encoding="utf-8"),
                         locate.generate_map(domains))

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
        route = locate.routes(self.domains, "captions")[0]
        capture = io.StringIO()
        with redirect_stdout(capture):
            locate.show_route(route, tests_only=True)
        test_routes = next(line for line in capture.getvalue().splitlines() if line.startswith("Tests: "))
        self.assertIn("tests/captions/", test_routes[7:].split(", "))
        self.assertNotIn("Owner:", capture.getvalue())

    def test_json_search_exposes_routes_and_exact_symbol_locations(self):
        capture = io.StringIO()
        with redirect_stdout(capture):
            self.assertEqual(locate.main(["--symbol", "Caption", "--json"]), 0)
        result = json.loads(capture.getvalue())
        self.assertIn("captions", [domain["id"] for domain in result["domains"]])
        self.assertTrue(result["symbols"][0]["definition_candidate"])
        self.assertTrue(result["symbols"][0]["path"].endswith("native/display.cpp"))
        self.assertGreater(result["symbols"][0]["line"], 0)
        self.assertEqual(len(result["tests"]), len(set(result["tests"])))

    def test_changed_routes_include_branch_local_renames_and_unknown_paths(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)

            def git(*args):
                return subprocess.check_output(
                    ["git", "-c", "user.name=Navigation test", "-c", "user.email=test@example.invalid",
                     *args], cwd=root, stderr=subprocess.PIPE).decode().strip()

            git("init", "-q")
            (root / "native").mkdir()
            for name in ("owner.cpp", "removed.cpp", "local.cpp", "staged.cpp"):
                (root / "native" / name).write_text("original\n")
            (root / ".gitignore").write_text("scratch/\n")
            git("add", ".")
            git("commit", "-qm", "base")
            base = git("rev-parse", "HEAD")
            git("branch", "upstream")
            (root / "native/owner.cpp").write_text("branch change\n")
            git("commit", "-qam", "branch change")
            branch = git("rev-parse", "HEAD")
            git("checkout", "-q", "upstream")
            (root / "upstream-only.txt").write_text("other branch\n")
            git("add", ".")
            git("commit", "-qm", "upstream changed")
            git("checkout", "-q", "--detach", branch)
            git("mv", "native/removed.cpp", "native/renamed.cpp")
            (root / "native/local.cpp").write_text("unstaged\n")
            (root / "native/staged.cpp").write_text("staged\n")
            git("add", "native/staged.cpp")
            (root / "new component.hpp").write_text("untracked\n")
            (root / "scratch").mkdir()
            (root / "scratch/generated.cpp").write_text("ignored\n")
            actual_base, paths = locate.changed_paths(root, "upstream")
            self.assertEqual(actual_base, base)
            self.assertEqual(paths, ["native/local.cpp", "native/owner.cpp", "native/removed.cpp",
                                     "native/renamed.cpp", "native/staged.cpp", "new component.hpp"])
            domain = {"id": "runtime", "label": "Runtime", "owners": [{"path": "native/"}],
                      "adapters": [], "consumers": [], "contracts": [], "tests": []}
            matched, changes, unmapped = locate.changed_routes(root, [domain], paths)
            self.assertEqual(matched, [domain])
            self.assertEqual([change["path"] for change in changes], paths[:-1])
            self.assertEqual(unmapped, ["new component.hpp"])
            with patch.object(locate, "ROOT", root), patch.object(locate, "load_registry", return_value=[domain]):
                capture = io.StringIO()
                with redirect_stdout(capture):
                    self.assertEqual(locate.main(["--changed", "upstream", "--json"]), 0)
                report = json.loads(capture.getvalue())
                self.assertEqual(report["unmapped_paths"], unmapped)
                self.assertEqual(report["base"], base)

    def test_changed_mode_requires_git_and_valid_revision(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            with self.assertRaisesRegex(ValueError, "requires a Git checkout"):
                locate.changed_paths(root, "HEAD")
            subprocess.run(["git", "init", "-q", str(root)], check=True)
            with self.assertRaises(ValueError):
                locate.changed_paths(root, "--help")

    def test_removed_directory_still_routes_its_old_children(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            owner = root / "upstream/runtime/engine/vulkan"
            owner.mkdir(parents=True)
            domain = {"id": "hal", "owners": [{"path": "upstream/runtime/engine/vulkan/"}],
                      "adapters": [], "consumers": [], "contracts": [], "tests": []}
            before = list(locate.path_routes(root, [domain], "upstream/runtime/engine/vulkan/Cargo.toml"))
            self.assertEqual(len(before), 1)
            owner.rmdir()
            self.assertEqual(list(locate.path_routes(root, [domain], "upstream/runtime/engine/vulkan/Cargo.toml")), before)

    def test_symbol_definition_precedes_general_owner_routes(self):
        for command in (["--symbol", "Caption"], ["Caption"]):
            with self.subTest(command=command):
                capture = io.StringIO()
                with redirect_stdout(capture):
                    self.assertEqual(locate.main(command), 0)
                lines = capture.getvalue().splitlines()
                self.assertIn("definition candidate [production]", lines[1])
                self.assertIn("native/display.cpp:", lines[1])
                self.assertIn("Tests:", capture.getvalue())



if __name__ == "__main__":
    unittest.main()
