"""Real SPU2 + SoundPipe discontinuity, including the public state-load entry."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess


def test_audio_timeline(tmp_path):
    root = Path(__file__).resolve().parents[2]
    runtime = root / "upstream/runtime"
    system = (runtime / "runtime/src/system.cpp").read_text()
    def body(signature):
        start = system.index(signature)
        return system[start:system.index("\n}", start) + 2]
    # Keep the public byte-loader, its real admission/restore ordering and the
    # complete retirement action; file I/O belongs to the state-layout suite.
    load = "\n".join((body("void retire_native_timeline(bool replacing_elf) {"),
                       body("static bool load_state_data("),
                       body("bool load_state(const std::uint8_t *data, std::size_t size) {")))
    setter = next(line for line in system.splitlines() if line.startswith("void set_audio_discontinuity_sink("))
    harness = (root / "tests/audio/audio_timeline_cpu.cpp").read_text()
    harness = harness.replace("// INSERT_PRODUCTION_LOAD_STATE", load)
    harness = harness.replace("// INSERT_PRODUCTION_SINK_SETTER", setter)
    source = tmp_path / "audio-timeline.cpp"
    source.write_text(harness)
    exe = tmp_path / "audio-timeline"
    compiler = shlex.split(os.environ.get("CXX") or shutil.which("c++") or "")
    assert compiler, "C++20 compiler required"
    command = [*compiler, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
               "-fsanitize=undefined", "-fno-sanitize-recover=all", "-pthread",
               "-I" + str(runtime / "runtime/src"), "-I" + str(runtime / "runtime/include"),
               "-I" + str(runtime / "host"), str(source), str(runtime / "host/stretch.cpp"),
               "-o", str(exe)]
    env = {k: v for k, v in os.environ.items() if not k.startswith("PS2_")}
    compiled = subprocess.run(command, env=env, capture_output=True, text=True, timeout=120)
    assert compiled.returncode == 0, compiled.stdout + compiled.stderr
    result = subprocess.run([str(exe)], env=env, capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "direct/adaptive PASS" in result.stdout
