"""Real native dialogue painter with controlled RAM/font/output boundaries."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class NativeDialogueInk(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory(prefix="dialogue-ink-")
        cls.addClassCleanup(cls.directory.cleanup)
        cls.executable = Path(cls.directory.name) / "dialogue-ink"
        runtime = ROOT / "upstream/runtime/runtime"
        for name in ("at1_ui_text.cpp", "at1_ui_text.hpp", "at1_name_text.cpp", "at1_native_ui.hpp", "at1_text_renderer.hpp"):
            target = runtime / ("src" if name.endswith(".cpp") else "include") / name
            assert (ROOT / "native" / name).is_file(), f"missing canonical source: {name}"
            assert not target.exists(), f"unexpected runtime mirror: {target}"
        subprocess.run([
            *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
            "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
            "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
            "-I", str(ROOT / "native"), "-I", str(runtime / "include"), str(ROOT / "tests/ui/native_dialogue_ink_cpu.cpp"),
            "-o", str(cls.executable),
        ], check=True, timeout=90)

    def test_centered_card_compensates_fixed_count_once(self):
        subprocess.run([str(self.executable), "centered-widget"], check=True, timeout=30,
                       env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

    def test_cache_capacity_never_changes_supported_glyphs(self):
        subprocess.run([str(self.executable), "glyph-capacity"], check=True, timeout=30,
                       env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

    def test_immutable_coverage_preserves_dynamic_draw_parameters(self):
        subprocess.run([str(self.executable), "coverage-parameters"], check=True, timeout=30,
                       env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

    def test_empty_reveal_completes_the_placement_without_a_canvas(self):
        subprocess.run([str(self.executable), "empty-reveal"], check=True, timeout=30,
                       env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

    def test_full_source_dialogue_canvas(self):
        for scenario in ("wide", "tall", "full-source"):
            with self.subTest(scenario=scenario):
                subprocess.run([str(self.executable), scenario], check=True, timeout=30,
                               env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

    def test_identical_opaque_ink_still_needs_a_live_receipt(self):
        subprocess.run([str(self.executable), "stable-ink"], check=True, timeout=30,
                       env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

    def test_identical_translated_layout_reuses_only_glyph_admission(self):
        subprocess.run([str(self.executable), "translated-source-proof"], check=True, timeout=30,
                       env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

    def test_speaker_ink_reuses_exact_opaque_pixels_without_reusing_changed_inputs(self):
        subprocess.run([str(self.executable), "speaker-ink"], check=True, timeout=30,
                       env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

    def test_saved_dialogue_continuation(self):
        subprocess.run([str(self.executable), "saved-continuation"], check=True, timeout=30,
                       env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

    def test_normal_dialogue_cells_preserve_fine_stroke_coverage(self):
        subprocess.run([str(self.executable), "fine-coverage"], check=True, timeout=30,
                       env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})


    def test_selected_dialogue_profile_does_not_leak_into_stock_labels(self):
        subprocess.run([str(self.executable), "selected-dialogue-profile"], check=True, timeout=30,
                       env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

    def test_refused_owned_draw_never_replays_source(self):
        for scenario in ("refused-receipt", "allocation-refusal", "submit-allocation-refusal"):
            with self.subTest(scenario=scenario):
                subprocess.run([str(self.executable), scenario], check=True, timeout=30,
                               env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

if __name__ == "__main__":
    unittest.main()
