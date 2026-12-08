"""The EE backing array is not a public borrow API."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import pytest

ROOT = Path(__file__).resolve().parents[2]


def test_guest_ram_backing_only_at_owner():
    owner = {
        "upstream/runtime/runtime/include/ps2/memory.hpp",
        "upstream/runtime/runtime/src/memory.cpp",
    }
    iop = {
        "iop.hpp", "hw.cpp", "cpu.cpp", "kernel.cpp", "libs.cpp",
        "spu2.cpp", "read_publication.hpp",
    }
    unexpected = []
    for root in ("native", "upstream/runtime/runtime", "upstream/runtime/host"):
        for path in (ROOT / root).rglob("*"):
            if path.suffix not in (".cpp", ".hpp", ".h", ".inc"):
                continue
            relative = path.relative_to(ROOT).as_posix()
            if relative in owner:
                continue
            source = re.sub(r"//[^\n]*|/\*[\s\S]*?\*/", "", path.read_text(encoding="utf-8"))
            if relative.startswith("upstream/runtime/runtime/src/iop/") and path.name in iop:
                # The IOP and SPU2 have independent RAM arrays.
                if re.search(r"\bps2\s*::\s*g_ram\b", source):
                    unexpected.append(relative)
            elif re.search(r"\bg_ram\b", source):
                unexpected.append(relative)
    assert not unexpected, "unguarded EE RAM backing borrows: " + ", ".join(unexpected)


@pytest.mark.parametrize("source", ["deferred_ram_strings", "deferred_ram_snapshot", "deferred_replay_digest"])
def test_deferred_ram_observations(tmp_path, source):
    binary = tmp_path / source
    subprocess.run([*shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O2",
                    "-Wall", "-Wextra", "-Werror", "-pthread",
                    "-I" + str(ROOT / "upstream/runtime/runtime/include"),
                    "-I" + str(ROOT / "upstream/runtime/runtime/src"), "-I" + str(ROOT / "native"),
                    str(Path(__file__).with_name(source + ".cpp")),
                    "-o", str(binary)], check=True, timeout=60)
    subprocess.run([binary], check=True, timeout=10)
