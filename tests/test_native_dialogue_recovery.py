"""Real retail text draw recovery with controlled font and render receipts.

Uses the normal text/UI transforms and original AOT bodies. The retail ELF and
AT1_GENERATED raw translation are supplied by tests/run_portable.py --aot; no
private catalog, installed game, Windows process or visual acceptance is implied.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
ELF = Path(os.environ.get("AT1_ELF", ROOT / "game-data/boot.elf"))
RAW = Path(os.environ.get("AT1_GENERATED", ROOT / "generated"))
sys.path.insert(0, str(ROOT / "tools"))
import instrument_text_units as text
import instrument_ui_text_units as ui
from test_native_ui_text import make_slices


@unittest.skipUnless(ELF.is_file() and (RAW / "units.hpp").is_file(),
                     "requires the exact retail ELF and AT1_GENERATED raw AOT")
class DialogueRecovery(unittest.TestCase):
    def test_original_draw_survives_native_refusal(self):
        runtime = ROOT / "upstream/runtime/runtime"
        self.assertEqual((ROOT / "native/at1_ui_text.cpp").read_bytes(),
                         (runtime / "src/at1_ui_text.cpp").read_bytes())
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            predecessor, staged = work / "text", work / "ui"
            text.instrument(RAW, predecessor, ELF, text.snapshot(RAW, ELF))
            ui.instrument(predecessor, staged, ELF, ui.snapshot(predecessor, ELF))
            slices = work / "dialogue-aot.cpp"
            make_slices(staged, slices, elf_path=ELF)
            binary = work / "dialogue-recovery"
            subprocess.run([
                os.environ.get("CXX", "g++"), "-std=c++20", "-O1", "-w",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-DUI_TEST_DIALOGUE_RECOVERY", "-DUI_TEST_CORE_HAS_SHARED_HEAP",
                "-I", ROOT / "native", "-I", runtime / "include", "-I", staged,
                ROOT / "tests/native_ui_text_test.cpp", slices,
                ROOT / "native/at1_font_raster.cpp", ROOT / "native/at1_name_text.cpp",
                ROOT / "native/at1_story_controls.cpp", ROOT / "native/at1_input_prompts.cpp",
                "-o", binary,
            ], check=True, timeout=180)
            subprocess.run([binary, ELF], check=True, timeout=30)


if __name__ == "__main__":
    unittest.main()
