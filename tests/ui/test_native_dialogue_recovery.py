"""Real retail text draw recovery with controlled font and render receipts.

Uses the normal text/UI transforms and original AOT bodies. The retail ELF and
AT1_GENERATED raw translation are supplied by tests/run_portable.py --aot; no
private catalog, installed game, Windows process or visual acceptance is implied.
"""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import os
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
from native_ui_text_build import ui_text_sources
ELF = Path(os.environ.get("AT1_ELF", ROOT / "game-data/boot.elf"))
RAW = Path(os.environ.get("AT1_GENERATED", ROOT / "generated"))
sys.path.insert(0, str(ROOT / "tools"))
import instrument_text_units as text
import instrument_ui_text_units as ui
import instrument_dialogue_pointer_units as dialogue
from test_native_ui_text import make_slices
from compile_native_text_overlay import BINDING


@unittest.skipUnless(ELF.is_file() and (RAW / "units.hpp").is_file(),
                     "requires the exact retail ELF and AT1_GENERATED raw AOT")
class DialogueRecovery(unittest.TestCase):
    def test_dialogue_admission_refusal_and_source_oracle(self):
        runtime = ROOT / "upstream/runtime/runtime"
        self.assertFalse((runtime / "src/at1_ui_text.cpp").exists())
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            predecessor, staged = work / "text", work / "ui"
            text.instrument(RAW, predecessor, ELF, text.snapshot(RAW, ELF))
            ui.instrument(predecessor, staged, ELF, ui.snapshot(predecessor, ELF))
            proven = work / "dialogue"
            dialogue.instrument(staged, proven, ELF)
            slices = work / "dialogue-aot.cpp"
            make_slices(proven, slices, elf_path=ELF)
            binary = work / "dialogue-recovery"
            subprocess.run([
                os.environ.get("CXX", "g++"), "-std=c++20", "-O1", "-w",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-DUI_TEST_DIALOGUE_RECOVERY",
                 "-include", ROOT / "tests/ee_pending_gcc.hpp",
                "-I", ROOT / "native", "-I", runtime / "include", "-I", staged,
                ROOT / "tests/native_ui_text_test.cpp", *ui_text_sources(ROOT), slices,
                ROOT / "native/at1_font_raster.cpp", ROOT / "native/at1_name_text.cpp",
                ROOT / "native/at1_story_controls.cpp", ROOT / "native/at1_input_prompts.cpp",
                "-o", binary,
            ], check=True, timeout=180)
            # Controlled EVD/mount and font boundaries, actual package/edit
            # readers and authentic retail AOT measure/draw consumers.
            original = "ア".encode("cp932") + b"\0"
            evd = (struct.pack("<7I", 1, 0, 0, 0, 0, 0, len(original)) +
                   original + b"\0" * (4 - len(original) % 4) + struct.pack("<3I", 0, 0, 0))
            initial = "А".encode("cp932") + b"\0"
            package = (b"AT1RU04\0" + b"".join(bytes.fromhex(BINDING[key]) for key in
                       ("elf_sha256", "rpk_sha256", "index_sha256")) +
                       struct.pack("<2I", 1, 1) + struct.pack("<2I", 1, len(evd)) +
                       hashlib.sha256(evd).digest() + evd +
                       struct.pack("<5I", 1, 0, 28, len(original), len(initial)) +
                       hashlib.sha256(original).digest() + initial)
            package += hashlib.sha256(package).digest()
            package_path, edit_path, source_path = (work / "dialogue.at1ru", work / "dialogue.at1text",
                                                    work / "original.evd")
            package_path.write_bytes(package)
            source_path.write_bytes(evd)
            replacement = ("Ёж проверяет длинную кириллицу и переносы. "
                           "Сверхдлинноесловобезпробеловдляпроверкиавтоматическогопереноса.\\n"
                           "Ещё одна строка, чтобы проверить нижний край панели.")
            edit_path.write_text("AT1TEXT1\t" + hashlib.sha256(package).hexdigest() +
                                 "\nEvent/1.evd:dialogue/0\t0\t" + replacement + "\n", encoding="utf-8")
            subprocess.run([binary, ELF, package_path, edit_path, source_path], check=True, timeout=30)


if __name__ == "__main__":
    unittest.main()
