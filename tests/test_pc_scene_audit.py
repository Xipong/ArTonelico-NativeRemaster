import importlib.util
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_pc_scene_sprite_owner import scope

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("scene_audit", ROOT / "tools/summarize_pc_scene_audit.py")
AUDIT = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(AUDIT)


def line(n, route="pc", reason="current", wide=1):
    return (f"[at1-scene-audit] frame={n} route={route} raster=2560x1440 viewport=2560x1440 "
            f"wide_source={wide} detail=0,1,0,0,0,0 reason={reason}\n")


class SceneAuditTest(unittest.TestCase):
    def test_counts_ranges_and_grouping(self):
        partial = AUDIT.summarize([line(2), line(7, "gs", "render-target feedback", 0),
                                   line(4, "gs", "mipmaps"), line(3, "gs", "mipmaps"),
                                   line(9), "[pc-scene] candidate only"], (1, 8))
        self.assertEqual(partial["recorded"], 4)
        self.assertEqual(partial["pc"], 1)
        self.assertEqual(partial["gs"], 3)
        self.assertEqual(partial["missing"], [[1, 1], [5, 6], [8, 8]])
        self.assertEqual(partial["fallbacks"][0]["reason"], "mipmaps")
        self.assertFalse(partial["fallbacks"][1]["wide_source"])
        self.assertEqual(partial["pc_rasters"], {"2560x1440->2560x1440": 1})

    def test_invalid_duplicate_utf16(self):
        with self.assertRaises(ValueError):
            AUDIT.summarize([line(3), line(3)], (1, 8))
        with self.assertRaises(ValueError):
            AUDIT.summarize(["[at1-scene-audit] malformed\n"], (1, 8))
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "out.log"
            log.write_text(line(2), encoding="utf-16")
            with AUDIT.open_log(log) as reader:
                self.assertEqual(AUDIT.summarize(reader, (2, 2))["pc"], 1)
        self.assertEqual(AUDIT.interval("25000,25500"), (25000, 25500))
        for value in ("0,1", "2,1", "1,4097", "1,2junk", "1,18446744073709551616"):
            with self.assertRaises(ValueError):
                AUDIT.interval(value)

    def test_production_window_guard(self):
        path = ROOT / "upstream/runtime/runtime/src/gs/gpu/gpu.cpp"
        launcher = (ROOT / "native/port_launcher.cpp").read_text()
        code = ("#include <charconv>\n#include <cstdint>\n#include <string_view>\n"
                "#include <cassert>\n#include <string>\n#include <stdexcept>\n"
                "using W = std::wstring;\n")
        for signature in ("[[noreturn]] void fail(", "void require(", "uint64_t decimal(",
                          "uint64_t validate_scene_audit("):
            code += scope(launcher, signature) + "\n"
        code += scope(path.read_text(), "struct SceneAudit {") + ";\n"
        code += """
int main() {
    assert(validate_scene_audit(L"400,403") == 403);
    assert(validate_scene_audit(L"18446744073709551615,18446744073709551615") == UINT64_MAX);
    auto max_range = SceneAudit::parse("18446744073709551615,18446744073709551615");
    assert(max_range.take(UINT64_MAX) && !max_range.take(UINT64_MAX));
    auto a = SceneAudit::parse("400,403");
    assert(!a.take(0) && !a.take(399));
    assert(a.take(400) && !a.take(400) && a.take(401) && !a.take(400));
    assert(a.take(403) && !a.take(404) && !a.take(402));
    for (std::string_view s : {"", "0,1", "9,8", "1,4097", "1,2junk", ",2", "1,",
                               "1,18446744073709551616", "1,2,3", " 1,2",
                               "+1,2", "000000000000000000001,2"}) {
        assert(!SceneAudit::parse(s).first);
        bool rejected = false;
        try { (void)validate_scene_audit(W(s.begin(), s.end())); }
        catch (const std::runtime_error &) { rejected = true; }
        assert(rejected);
    }
    a = SceneAudit::parse("10,4105");
    for (unsigned i = 10; i <= 4105; ++i) assert(a.take(i));
    assert(!a.remaining);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            src, exe = Path(tmp) / "test.cpp", Path(tmp) / "test"
            src.write_text(code)
            subprocess.run([os.getenv("CXX", "g++"), "-std=c++20", "-Wall", "-Wextra", "-Werror", "-o", str(exe), str(src)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
