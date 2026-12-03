"""Retail CPU differential for the native EVD parser against the original AOT slice."""
from __future__ import annotations

import hashlib
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

PROJECT = Path(__file__).resolve().parents[2]
ORIGINAL_SLICE = "88459c896ed92263605bc1272b238c4c13fb9220b481aedf080547e05a4c5881"


class NativeEventScript(unittest.TestCase):
    def test_all_installed_events_match_original_parser(self):
        unit_file = os.environ.get("AT1_EVENT_AOT_UNIT")
        event_dir = os.environ.get("AT1_EVENT_RETAIL_DIR")
        if not unit_file or not event_dir:
            self.skipTest("set AT1_EVENT_AOT_UNIT to original unit_0025.cpp and AT1_EVENT_RETAIL_DIR to installed Event/")
        source = Path(unit_file).read_text(encoding="utf-8")
        old = source[source.index("L_00195DD0:\n"):source.index("L_00196014:\n")]
        self.assertEqual(hashlib.sha256(old.encode()).hexdigest(), ORIGINAL_SLICE)
        event_dir = Path(event_dir).resolve(strict=True)
        elf = Path(os.environ.get("AT1_ELF", PROJECT / "game-data/boot.elf"))
        self.assertEqual({p.name for p in event_dir.glob("*.evd")}, {f"{index}.evd" for index in range(976)})

        flags = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"] \
            if os.environ.get("AT1_EVENT_SANITIZE") == "1" else []
        with tempfile.TemporaryDirectory(prefix="at1-event-script-") as tmp:
            fixture = Path(tmp) / "event.cpp"
            binary = Path(tmp) / "event"
            base = (PROJECT / "tests/runtime/native_event_script_cpu.cpp").read_text(encoding="utf-8")
            fixture.write_text(base + "\nnamespace {\nvoid original_parser(Cpu &c) {\n" + old +
                               "L_00196014:\n    c.pc = 0x196014;\n}\n}\n", encoding="utf-8")
            subprocess.run([*shlex.split(os.environ.get("CXX", "g++ -mavx2")),
                            "-std=c++20", "-O1", "-g", *flags, "-I" + str(PROJECT / "native"),
                            "-I" + str(PROJECT / "upstream/runtime/runtime/include"),
                            "-I" + str(PROJECT / "upstream/runtime/engine/include"),
                            str(PROJECT / "upstream/runtime/engine/event.cpp"),
                            str(PROJECT / "native/at1_event_script.cpp"), str(fixture),
                            "-o", str(binary)], check=True, timeout=120)
            subprocess.run([str(binary), str(elf), str(event_dir)], check=True, timeout=90)


if __name__ == "__main__":
    unittest.main()
