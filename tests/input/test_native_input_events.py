"""Exercise ordered input at the public game boundary and through a recorded stream."""
import os

from native_fixture_build import NativeProgram, ROOT, SECTIONS, SANITIZERS, run_native

RUNTIME = ROOT / "upstream/runtime"
test_timeline = NativeProgram(("tests/input/native_input_events.cpp",), ("native",),
                              ("-O1", *SANITIZERS), timeout=60).test(environment={"ASAN_OPTIONS": "detect_leaks=0"})


def test_live_and_recorded_controller_ticks(tmp_path):
    # The fixture includes system.cpp to drive the actual replay clock. Drop
    # unrelated machine entry points before COFF resolves their imports.
    entry = ROOT / 'tests/file_io_main.cpp'
    windows = os.name == 'nt'
    binary = NativeProgram(
        ("tests/input/runtime_input_events.cpp", "tests/ee_hotload_stubs.cpp",
         "native/at1_native_controller.cpp", RUNTIME / "core/runtime/src/os.cpp")
        + (() if windows else (entry,)),
        (RUNTIME/"runtime/include", RUNTIME/"runtime/src", RUNTIME/"engine/include", RUNTIME/"host", "native"),
        ("-O0", *SECTIONS, "-pthread", "-include", ROOT/"tests/ee_pending_gcc.hpp", "-Wl,--gc-sections"),
        compiler='clang++' if windows else 'c++', llvm_entry=entry if windows else None,
        link=('-municode', '-lsynchronization') if windows else (),
        timeout=240).build(tmp_path/"game-input")
    replay = tmp_path / "inputs.txt"
    replay.write_text("ps2-inputs 2\ncheck-every 15 slices 64\nstart power-on frame 0\n"
                      "p1 1 2000 211 128 128 128 255 255 1 255 255\n"
                      "p2 1 4000 128 128 128 128 255 255 1 73 91\n"
                      "p2 3 4000 128 128 128 128 255 255 0 255 255\n"
                      "p1 4 0000 211 128 128 128 255 255 1 255 255\ne 4\n")
    run_native(binary, replay)
    opening = tmp_path / "opening.inputs"
    run_native(binary, "boot-mode", opening)
    assert "start power-on frame 0\nboot-mode at1-skip-title-opening\n" in opening.read_text()
    recorded = tmp_path / "cold.inputs"
    run_native(binary, "read-polls", recorded)
    assert "boot-mode" not in recorded.read_text()
    assert [line for line in recorded.read_text().splitlines() if line.startswith("io-wait")] == [
        "io-wait 1 2", "io-wait 4 4"]
