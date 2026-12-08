"""The recorder publishes pad history before late checkpoints and reports filesystem failures."""
import os
from pathlib import Path
import shlex
import signal
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]


def test_checkpoints_keep_their_original_positions(tmp_path):
    binary = tmp_path / "journal"
    subprocess.run([*shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-Wall", "-Wextra",
                    "-Werror", "-I" + str(ROOT / "upstream/runtime/runtime/src"),
                    str(Path(__file__).with_name("replay_journal.cpp")), "-o", binary], check=True)
    subprocess.run([binary, tmp_path / "recording.inputs"], check=True, timeout=10)


def test_retail_recorder_detects_incomplete_flushes(tmp_path):
    resource = pytest.importorskip("resource")
    if not os.environ.get("AT1_RETAIL_PLAYER") or not os.environ.get("AT1_INSTALLED_GAME_DATA"):
        pytest.skip("requires the retail PLAYER and installed game data")
    player = Path(os.environ["AT1_RETAIL_PLAYER"]).resolve(strict=True)
    install = Path(os.environ["AT1_INSTALLED_GAME_DATA"]).resolve(strict=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith("PS2_")}
    env.update(PS2_NO_LIMIT="1", PS2_NO_WATCHDOG="1", XDG_CACHE_HOME=str(tmp_path / "cache"))

    def record(name, limit=None, target=None, pass_fds=()):
        (tmp_path / name).mkdir()
        if target is None:
            target = tmp_path / (name + ".inputs")

        def limit_file_size():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))
        result = subprocess.run([player, install, "--record", target, "--frames", "61", "--rtc", "1660000000",
                                 "--user-data", tmp_path / name], env=env, capture_output=True, timeout=90,
                                pass_fds=pass_fds, preexec_fn=limit_file_size if limit is not None else None)
        return result, target

    control, output = record("control")
    assert control.returncode == 0, control.stderr.decode(errors="replace")
    data = output.read_bytes()
    assert data.endswith(b"e 61\n") and b"h 60 " in data
    if Path("/dev/fd").is_dir():
        reader, writer = os.pipe()
        with os.fdopen(reader, "rb") as linear:
            try:
                streamed, _ = record("pipe", target=Path(f"/dev/fd/{writer}"), pass_fds=(writer,))
            finally:
                os.close(writer)
            assert streamed.returncode == 0, streamed.stderr.decode(errors="replace")
            # The wall-clock stamp can roll over between the two runs.
            commands = lambda raw: [line for line in raw.splitlines() if not line.startswith(b"recorded ")]
            assert commands(linear.read()) == commands(data)

    # Fail first in the header, then in the periodic flush, then only in
    # the final trailer. A short recording prefix never counts as success.
    for name, cap in (("header", 1), ("periodic", data.index(b"h 60 ")), ("trailer", len(data) - 1)):
        result, failed = record(name, cap)
        assert result.returncode == 2, result.stderr.decode(errors="replace")
        assert b"[replay] cannot write recording" in result.stderr
        assert failed.stat().st_size == cap
