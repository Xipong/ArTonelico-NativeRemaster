"""The recorder publishes pad history before late checkpoints and reports filesystem failures."""
import os
from pathlib import Path
import shlex
import subprocess
import sys

import pytest
from native_fixture_build import runtime_core

ROOT = Path(__file__).resolve().parents[2]


def test_checkpoints_keep_their_original_positions(tmp_path):
    binary = tmp_path / "journal"
    faults = (["-DAT1_TEST_PIPE_ERRORS", *("-Wl,--wrap=" + name for name in ("tmpfile", "fwrite", "fread", "fflush"))]
              if sys.platform.startswith("linux") else [])
    subprocess.run([*shlex.split(os.environ.get("CXX", "g++")), *faults, "-std=c++20", "-Wall", "-Wextra",
                    "-Werror", "-I" + str(runtime_core() / "runtime/src"),
                    str(Path(__file__).with_name("replay_journal.cpp")), "-o", binary], check=True)
    subprocess.run([binary, tmp_path / "recording.inputs"], check=True, timeout=10)


def test_retail_recorder_detects_incomplete_flushes(tmp_path):
    if os.name != "posix" or not Path("/dev/fd").is_dir():
        pytest.skip("requires a POSIX recording pipe")
    if not os.environ.get("AT1_RETAIL_PLAYER") or not os.environ.get("AT1_INSTALLED_GAME_DATA"):
        pytest.skip("requires the retail PLAYER and installed game data")
    player = Path(os.environ["AT1_RETAIL_PLAYER"]).resolve(strict=True)
    install = Path(os.environ["AT1_INSTALLED_GAME_DATA"]).resolve(strict=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith("PS2_")}
    env.update(PS2_NO_LIMIT="1", PS2_NO_WATCHDOG="1", XDG_CACHE_HOME=str(tmp_path / "cache"))

    def command(name, target):
        folder = tmp_path / name
        folder.mkdir()
        return [player, install, "--record", target, "--frames", "99", "--rtc", "1660000000",
                "--user-data", folder]

    regular = tmp_path / "regular.inputs"
    subprocess.run(command("regular", regular), env=env, capture_output=True, check=True, timeout=90)
    data = regular.read_bytes()
    assert data.endswith(b"e 99\n") and b"h 60 " in data

    # Close the reader before the first write, after the initial header, or
    # after the 60-frame flush. The remaining frames precede the next flush.
    for name, stop_after in (("header", b""), ("periodic", b"card "), ("final", b"h 60 "), ("pipe", None)):
        reader, writer = os.pipe()
        sink = Path(f"/dev/fd/{writer}")
        with os.fdopen(reader, "rb") as inputs, (tmp_path / f"{name}.log").open("w+b") as log:
            if stop_after == b"":
                inputs.close()
            try:
                process = subprocess.Popen(command(name, sink), env=env, stdout=log, stderr=log, pass_fds=(writer,))
            finally:
                os.close(writer)
            try:
                if stop_after is None:
                    streamed = inputs.read()
                    # Wall time can cross a second between the two runs.
                    def commands(raw):
                        return [line for line in raw.splitlines() if not line.startswith(b"recorded ")]
                    assert commands(streamed) == commands(data)
                elif stop_after:
                    for line in inputs:
                        if line.startswith(stop_after):
                            break
                    else:
                        pytest.fail(f"recording ended before {stop_after!r}")
                    inputs.close()
                status = process.wait(timeout=90)
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()
            log.seek(0)
            diagnostics = log.read()
            if stop_after is None:
                assert status == 0, diagnostics.decode(errors="replace")
            else:
                assert status == 2, diagnostics.decode(errors="replace")
                assert b"[replay] cannot write recording" in diagnostics
                assert (b"[replay] recording the pad" in diagnostics) == bool(stop_after)


def test_retail_replay_checks_only_observations_in_the_recording(tmp_path):
    if not os.environ.get("AT1_RETAIL_PLAYER") or not os.environ.get("AT1_INSTALLED_GAME_DATA"):
        pytest.skip("requires the retail PLAYER and installed game data")
    player = Path(os.environ["AT1_RETAIL_PLAYER"]).resolve(strict=True)
    install = Path(os.environ["AT1_INSTALLED_GAME_DATA"]).resolve(strict=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith("PS2_")}
    env.update(PS2_NO_LIMIT="1", PS2_NO_WATCHDOG="1")

    def run(name, *args):
        folder = tmp_path / name
        folder.mkdir()
        return subprocess.run([player, install, "--rtc", "1660000000", "--user-data", folder, *args],
                              env=env, capture_output=True, text=True, timeout=90)

    original = tmp_path / "original.inputs"
    recorded = run("record", "--record", original, "--frames", "64")
    assert recorded.returncode == 0, recorded.stderr
    lines = original.read_text().splitlines()
    last_check = next(line for line in lines if line.startswith("h 60 "))

    # A late checkpoint still hashes frames without an earlier comparison.
    # An unpatched suffix and a pad-only recording remain playable.
    for name, retained in (("sparse", [last_check]), ("pads", [])):
        inputs = tmp_path / f"{name}.inputs"
        inputs.write_text("\n".join(line for line in lines if not line.startswith("h ") or line in retained) + "\n")
        replay = run(name, "--replay", inputs)
        assert replay.returncode == 0, replay.stderr
        assert f"to 64, {len(retained)} checkpoints all equal" in replay.stderr

    changed = tmp_path / "changed.inputs"
    changed.write_text(original.read_text().replace(last_check, f"h 60 {int(last_check.split()[2], 16) ^ 1:08x}"))
    for name, args in (("strict", []), ("continue", ["--replay-continue"])):
        replay = run(name, "--replay", changed, *args)
        assert replay.returncode == 3, replay.stderr
        assert "checkpoint at 60 differs" in replay.stderr
        assert ("played on to frame 64" in replay.stderr) == bool(args)
