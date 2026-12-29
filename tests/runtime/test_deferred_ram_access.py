"""The EE backing array is not a public borrow API."""
from pathlib import Path
import re
import os
import shlex
import subprocess
import pytest
from native_fixture_build import runtime_core, NativeProgram, WARNINGS, compile_objects, run_native

ROOT = Path(__file__).resolve().parents[2]


def test_guest_ram_backing_only_at_owner():
    owner = {
        "upstream/runtime/core/runtime/include/ps2/ram_layout.hpp",
        "upstream/runtime/core/runtime/include/ps2/ee_memory.hpp",
        "upstream/runtime/core/runtime/include/ps2/deferred_ram.hpp",
        "upstream/runtime/core/runtime/include/ps2/deferred_transfers.inl",
        "upstream/runtime/core/runtime/include/ps2/watched_ram.hpp",
        "upstream/runtime/core/runtime/src/ee/memory.cpp",
    }
    iop = {"cpu_memory.hpp", "cpu.cpp", "hw.cpp", "kernel.cpp", "library_services.inl", "spu2.cpp"}
    unexpected = []
    for root in ("native", "upstream/runtime/runtime", "upstream/runtime/host", "upstream/runtime/core/runtime"):
        for path in (ROOT / root).rglob("*"):
            if path.suffix not in (".cpp", ".hpp", ".h", ".inc", ".inl"):
                continue
            relative = path.relative_to(ROOT).as_posix()
            if relative in owner:
                continue
            source = re.sub(r"//[^\n]*|/\*[\s\S]*?\*/", "", path.read_text(encoding="utf-8"))
            if relative.startswith("upstream/runtime/core/runtime/src/iop/") and path.name in iop:
                # The IOP and SPU2 have independent RAM arrays.
                if re.search(r"\bps2\s*::\s*g_ram\b", source):
                    unexpected.append(relative)
            elif re.search(r"\bg_ram\b", source):
                unexpected.append(relative)
    assert not unexpected, "unguarded EE RAM backing borrows: " + ", ".join(unexpected)


@pytest.mark.parametrize("source", ["deferred_ram_strings", "deferred_ram_snapshot", "deferred_replay_digest"])
def test_deferred_ram_observations(tmp_path, source):
    binary = NativeProgram(
        (f'tests/runtime/{source}.cpp',),
        includes=('upstream/runtime/runtime/include', 'upstream/runtime/runtime/src', 'native'),
        flags=('-O2', *WARNINGS, '-pthread'), compiler='g++', timeout=60,
    ).build(tmp_path / source)
    run_native(binary, timeout=10)


def test_linked_ram_rebuild_boundary(tmp_path):
    """The CPU fixture must work with PLAYER linkage and no projection tree in its dependencies."""
    compiler = shlex.split(os.environ.get("CXX", "g++"))
    owner = tmp_path / "owner.cpp"
    owner.write_text('#include "ps2/memory.hpp"\n#include "ps2/ram_publication.inl"\n')
    flags = ["-std=c++20", "-DAT1_LINKED_RAM", "-pthread", *WARNINGS,
             "-I" + str(ROOT / "upstream/runtime/runtime/include"), "-I" + str(runtime_core() / "runtime/include")]
    consumer = ROOT / "tests/runtime/deferred_ram_snapshot.cpp"
    objects = compile_objects([consumer, owner], compiler, flags, tmp_path, dependencies=True)
    reader, writer = [path.with_suffix(".d").read_text() for path in objects]
    assert "projected_ram.hpp" in writer
    for private in ("projected_ram.hpp", "ram_publication.inl", "deferred_transfers.inl", "at1_scene_source.hpp", "source_witnesses.inc"):
        assert private not in reader
    binary = tmp_path / "linked-ram"
    subprocess.run([*compiler, *objects, "-pthread", "-o", binary], check=True)
    run_native(binary, timeout=10)
