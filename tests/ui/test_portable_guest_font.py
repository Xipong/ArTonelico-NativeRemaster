"""Render real bundled Cyrillic into the Linux guest tile contract."""
import hashlib
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


@unittest.skipUnless(sys.platform.startswith("linux"), "Linux portable backend")
class PortableGuestFont(unittest.TestCase):
    def test_pinned_mplus_guest_tiles(self):
        bundled = ROOT / "assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf"
        digest = hashlib.sha256(bundled.read_bytes()).hexdigest()
        with tempfile.TemporaryDirectory() as temp_dir:
            temp = Path(temp_dir)
            font = temp / "MPLUSRounded1c-Medium.ttf"
            shutil.copyfile(bundled, font)
            stb = temp / "stb.cpp"
            stb.write_text('#define STB_TRUETYPE_IMPLEMENTATION\n#include "at1_caption_outline.hpp"\n')
            exe = temp / "portable-font"
            subprocess.run(
                [*shlex.split(os.environ.get("CXX", "c++")), "-std=c++20",
                 "-Wall", "-Wextra", "-Werror", "-O1",
                 "-I" + str(ROOT / "native"),
                 "-I" + str(ROOT / "upstream/runtime/runtime/include"), "-I" + str(ROOT / "upstream/runtime/core/runtime/include"),
                 '-DAT1_PC_FONT_SHA256="' + digest + '"',
                 str(ROOT / "native/at1_font_raster.cpp"),
                 str(ROOT / "tests/ui/portable_guest_font_cpu.cpp"),
                 str(stb), "-o", str(exe)],
                check=True, timeout=90,
            )
            subprocess.run([str(exe), str(font)], check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
