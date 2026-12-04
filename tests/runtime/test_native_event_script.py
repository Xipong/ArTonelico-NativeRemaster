"""Compare event data published to guest memory with the original retail parser."""
import os
from pathlib import Path
import shlex
import struct
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]


@pytest.fixture(scope="module")
def event_parser(tmp_path_factory):
    unit = os.environ.get("AT1_EVENT_AOT_UNIT")
    if not unit and os.environ.get("AT1_GENERATED"):
        unit = Path(os.environ["AT1_GENERATED"]) / "unit_0025.cpp"
    if not unit:
        pytest.skip("requires original AOT (portable --aot)")
    elf = Path(os.environ.get("AT1_ELF", ROOT / "game-data/boot.elf"))
    source = Path(unit).read_text()
    parser = source[source.index("L_00195DD0:"):source.index("L_00196014:")]
    work = tmp_path_factory.mktemp("event-parser")
    (work / "retail_event_parser.inc").write_text(parser + "L_00196014: c.pc = 0x196014;\n")
    binary = work / "event"
    engine = ROOT / "upstream/runtime/engine"
    flags = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"] \
        if os.environ.get("AT1_EVENT_SANITIZE") == "1" else []
    subprocess.run([
        *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", *flags,
        "-I" + str(work), "-I" + str(ROOT / "native"), "-I" + str(engine / "include"),
        "-I" + str(ROOT / "upstream/runtime/runtime/include"), engine / "event.cpp",
        ROOT / "native/at1_event_script.cpp", Path(__file__).with_name("native_event_script_cpu.cpp"),
        "-o", binary,
    ], check=True, timeout=120)
    return binary, elf


def words(*values):
    return struct.pack(f"<{len(values)}I", *values)


def evd_string(value):
    value += b"\0"
    return words(len(value)) + value + bytes(4 - len(value) % 4)


def test_dialogue_choices_and_invalid_events(event_parser, tmp_path):
    end = 0x7ffff03f
    streams = words(1, end, 1, end)
    (tmp_path / "0.evd").write_bytes(words(0) + streams + words(0))
    dialogue = words(1, 2, 3, 4, 5) + evd_string(b"ABC")
    choices = words(2) + evd_string(b"Yes") + evd_string(b"No")
    (tmp_path / "1.evd").write_bytes(words(1) + dialogue + streams + words(1) + choices)
    run = subprocess.run([*event_parser, tmp_path, "2"], check=True, capture_output=True,
                         text=True, timeout=90)
    assert "dialogues=1 stream_words=4 choice_groups=1 choices=2" in run.stdout


def test_all_installed_events_match_original_parser(event_parser):
    directory = os.environ.get("AT1_EVENT_RETAIL_DIR")
    if not directory:
        pytest.skip("requires installed Event directory with 976 retail EVD files")
    subprocess.run([*event_parser, directory, "976"], check=True, timeout=90)
