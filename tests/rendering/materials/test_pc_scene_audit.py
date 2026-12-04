
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import importlib.util
import os
import subprocess
import tempfile
import unittest

from cpp_fixture_support import scope

ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location("scene_audit", ROOT / "tools/summarize_pc_scene_audit.py")
AUDIT = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(AUDIT)


def line(n, route="native", reason="current", wide=1, fitted="2560x1440+0,0"):
    return (f"[at1-scene-audit] frame={n} route={route} raster=2560x1440 viewport=2560x1440 "
            f"fitted={fitted} wide_source={wide} detail=0,1,0,0,0,0 reason={reason}\n")


class SceneAuditTest(unittest.TestCase):
    def test_counts_ranges_and_grouping(self):
        partial = AUDIT.summarize([line(2), line(7, "source-import", "movie upload", 0),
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
        audit = AUDIT.summarize(frames, (1, 3))
        self.assertEqual(audit["fitted_rects"], {"native": {"2558x1439+0,0": 1}, "source-import": {"1918x1439+320,0": 1, "2560x1440+0,0": 1}})
        self.assertEqual(audit["source_imports"][0]["examples"], [
            {"frame": 2, "detail": "0,1,0,0,0,0", "fitted": "1918x1439+320,0"},
            {"frame": 3, "detail": "0,1,0,0,0,0", "fitted": "2560x1440+0,0"}])
        with self.assertRaises(ValueError):
            AUDIT.summarize([frames[1].replace('+320,0', '+320')], (2, 2))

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
                    self.assertEqual(AUDIT.main([str(log), '--frames', '1,2',
                                                '--require-native-wide', '3198x1799->2558x1439+0,0']), status)

    def test_join_presented_source_not_nearest_audit_line(self):
        lines = [line(3), line(1),
                 "[present-capture] frame 2: native present rejected; nothing saved",
                 line(2, "source-import", "allocation refused"),
                 "[present-capture] frame 1: saved (2560x1440 drawable, 2560x1440 source)",
                 "[present-capture] frame 4: saved (2560x1440 drawable, 640x448 source)",
                 "[present-capture] frame 5: saved (2560x1440 drawable, 640x448 source)"]
        report = AUDIT.summarize(lines, (1, 4))
        found, uncorrelated = report["saved_drawables"]
        self.assertEqual((found["frame"], found["drawable"], found["selection"]["route"]),
                         (1, "2560x1440", "native"))
        self.assertEqual(uncorrelated, {"frame": 4, "drawable": "2560x1440", "selection": None})
        for extra in (line(1), lines[-3]):
            with self.assertRaises(ValueError):
                AUDIT.summarize(lines + [extra], (1, 4))

    def test_native_draw_and_source_memory_import_are_separate_routes(self):
        trace = [line(1, 'native'), line(2, 'source-import', 'movie upload', wide=0)]
        report = AUDIT.summarize(trace, (1, 2))
        self.assertEqual((report['native'], report['source_import']), (1, 1))
        self.assertEqual(report['source_imports'], [{'wide_source': False, 'reason': 'movie upload', 'count': 1,
            'examples': [{'frame': 2, 'detail': '0,1,0,0,0,0', 'fitted': '2560x1440+0,0'}]}])

    def test_retired_routes_and_missing_fitted_evidence_are_rejected(self):
        for record in (line(1, 'pc'), line(1, 'gs'), line(1).replace('fitted=2560x1440+0,0 ', '')):
            with self.assertRaisesRegex(ValueError, 'malformed audit record'):
                AUDIT.summarize([record], (1, 1))

    def test_invalid_duplicate_utf16(self):
        with self.assertRaises(ValueError):
            AUDIT.summarize([line(3), line(3)], (1, 8))
        with self.assertRaises(ValueError):
            AUDIT.summarize(["[at1-scene-audit] malformed\n"], (1, 8))
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "out.log"
            log.write_text(line(2), encoding="utf-16")
            with AUDIT.open_log(log) as reader:
                self.assertEqual(AUDIT.summarize(reader, (2, 2))["native"], 1)
        self.assertEqual(AUDIT.interval("25000,25500"), (25000, 25500))
        for value in ("0,1", "2,1", "1,4097", "1,2junk", "1,18446744073709551616"):
            with self.assertRaises(ValueError):
                AUDIT.interval(value)

    def test_only_bracketed_wide_imports_count_as_interruptions(self):
        frames = [line(1), line(2, 'source-import', 'missing image'), line(3),
                  line(4, 'source-import', 'missing owner'), line(5, 'source-import', 'missing image'), line(6),
                  line(7, 'source-import', 'movie', wide=0), line(8),
                  line(9, 'source-import', 'missing owner'), line(11), line(12, 'source-import', 'missing image')]
        audit = AUDIT.summarize(frames, (1, 12))
        self.assertEqual(audit['missing'], [[10, 10]])
        self.assertEqual(audit['wide_route_interruptions'], {
            'count': 2, 'single_frame': 1,
            'examples': [{'first': 2, 'last': 2, 'reasons': ['missing image']},
                         {'first': 4, 'last': 5, 'reasons': ['missing image', 'missing owner']}]})

    def test_production_log_reports_fitted_output_on_both_routes(self):
        runtime = ROOT / 'upstream/runtime/runtime'
        source = (runtime / 'src/render/gpu/gpu.cpp').read_text()
        code = '#include <cstdint>\n#include <cstdio>\n#include "ps2/native_video.hpp"\n'
        code += 'namespace native_video=ps2::native_video;\nunsigned g_surface_width=2559, g_surface_height=1439;\n'
        for signature in ('static native_video::Rect original_output_rect()', 'static void audit_scene('):
            code += scope(source, signature) + '\n'
        code += '''
int main() {
    const auto candidate = native_video::fit(g_surface_width, g_surface_height, true);
    const std::uint32_t blit[8]{2560,1792,0,0,0,unsigned(candidate.width),unsigned(candidate.height),0};
    const std::uint32_t detail[6]{};
    audit_scene(1,true,true,blit,"deferred",detail,candidate);
    audit_scene(2,false,true,blit,"no full clear",detail,candidate);
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            src, exe = Path(tmp) / 'fit.cpp', Path(tmp) / 'fit'
            src.write_text(code)
            subprocess.run([os.getenv('CXX', 'g++'), '-std=c++20', '-Wall', '-Wextra', '-Werror',
                            '-I', str(ROOT / 'native'), '-I', str(runtime / 'include'),
                            '-o', str(exe), str(src)], check=True)
            proc = subprocess.run([str(exe)], check=True, capture_output=True, text=True)
        summary = AUDIT.summarize(proc.stderr.splitlines(), (1, 2))
        self.assertEqual(summary['fitted_rects'], {'native': {'2558x1439+0,0': 1},
                                                   'source-import': {'1918x1439+320,0': 1}})

    def test_production_window_guard(self):
        path = ROOT / "upstream/runtime/runtime/src/render/gpu/gpu.cpp"
        launcher = (ROOT / "native/port_launcher.cpp").read_text()
        code = ("#include <charconv>\n#include <cstdint>\n#include <string_view>\n"
                "#include <cassert>\n#include <string>\n#include <stdexcept>\n"
                "using W = std::wstring;\n")
        for signature in ("[[noreturn]] void fail(", "void require(", "uint64_t decimal(",
                          "uint64_t validate_source_range("):
            code += scope(launcher, signature) + "\n"
        code += scope(path.read_text(), "struct SceneAudit {") + ";\n"
        code += """
int main() {
    assert(validate_source_range(L"400,403", "--scene-audit", 1) == 403);
    assert(validate_source_range(L"18446744073709551615,18446744073709551615", "--scene-audit", 1) == UINT64_MAX);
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
        try { (void)validate_source_range(W(s.begin(), s.end()), "--scene-audit", 1); }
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


    def test_source_binding_cache_tracks_leases_and_generation(self):
        gpu = ROOT / "upstream/runtime/runtime/src/render/gpu"
        source = (gpu / "hwdraw.cpp").read_text()
        # Exercise the production fixed-set cache with fake HAL group handles.
        # Nothing here duplicates its hit, victim or retirement policy.
        code = """
#include <at1/hal.h>
#include <array>
#include <cassert>
#include <cstdint>
#include <memory>
#include <stdexcept>
struct At1HalDescriptorSetImpl {};
struct DecodedTexture {};
unsigned creates=0,releases=0;
namespace memlog {
void del_group(At1HalDescriptorSet group) { ++releases;delete group; }
}
"""
        for symbol in ("struct SceneBindingKey {", "struct SceneBindingKeyHash {",
                       "class SourceSceneBindings {"):
            code += scope(source, symbol) + ";\n"
        code += """
int main() {
    SourceSceneBindings cache;
    cache.begin_source(1);
    auto owner=std::make_shared<DecodedTexture>();
    std::weak_ptr<DecodedTexture> lease=owner;
    SceneBindingKey key{};
    key.image=reinterpret_cast<At1HalTextureView>(16);
    bool hit=false;
    const auto create=[] { ++creates;return new At1HalDescriptorSetImpl; };
    const auto group=cache.get(key,owner,create,hit);
    assert(group && !hit && creates==1);
    owner.reset();
    assert(!lease.expired()); // decoder accounting still sees the live lease
    cache.begin_source(1);
    assert(cache.get(key,lease.lock(),create,hit)==group && hit && creates==1);
    auto missing=key;
    missing.image=reinterpret_cast<At1HalTextureView>(32);
    assert(!cache.get(missing,{},[]()->At1HalDescriptorSet{return nullptr;},hit) && !hit);
    bool failed=false;
    try {
        cache.get(missing,{},[]()->At1HalDescriptorSet{throw std::runtime_error("bind");},hit);
    } catch (const std::runtime_error &) {failed=true;}
    assert(failed && releases==0 && cache.get(key,lease.lock(),create,hit)==group && hit);
    cache.begin_source(2);
    assert(lease.expired() && releases==1);
    assert(cache.get(key,{},create,hit) && !hit && creates==2);
    cache.clear();
    assert(releases==2);
    cache.clear();
    assert(releases==2);
    // More keys than the entire fixed cache cannot cause unbounded retention.
    for(unsigned i=1;i<=200;++i) {
        key.image=reinterpret_cast<At1HalTextureView>(std::uintptr_t(i)*16);
        assert(cache.get(key,{},create,hit));
    }
    assert(creates-releases<=32);
    cache.clear();
    assert(creates==releases);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            src, exe = Path(tmp) / "bindings.cpp", Path(tmp) / "bindings"
            src.write_text(code)
            subprocess.run([os.getenv("CXX", "g++"), "-std=c++20", "-Wall", "-Wextra",
                            "-Werror", "-I", str(ROOT / "native/hal/include"),
                            "-o", str(exe), str(src)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
