"""Real native dialogue painter with controlled RAM/font/output boundaries."""
from pathlib import Path
import os
import shlex
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tests'))
from native_ui_text_build import ui_text_sources


class NativeDialogueInk(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory(prefix="dialogue-ink-")
        cls.addClassCleanup(cls.directory.cleanup)
        cls.executable = Path(cls.directory.name) / "dialogue-ink"
        runtime = ROOT / "upstream/runtime/runtime"
        subprocess.run([
            *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
            "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
            "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
            "-I", str(ROOT / "native"), "-I", str(runtime / "include"), str(ROOT / "tests/ui/native_dialogue_ink_cpu.cpp"), *ui_text_sources(ROOT),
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

    def test_repeated_dialogue_respects_fade_position_and_refused_draws(self):
        subprocess.run([str(self.executable), "stable-ink"], check=True, timeout=30,
                       env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

    def test_translated_text_respects_source_edits_and_font_changes(self):
        subprocess.run([str(self.executable), "translated-source-proof"], check=True, timeout=30,
                       env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})

    def test_speaker_pixels_follow_text_face_tint_and_position(self):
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
