"""An ending PS2_TIME interval survives fast PLAYER shutdown."""
import os
from pathlib import Path
import re
import subprocess

import pytest


@pytest.mark.parametrize("window", [False, True], ids=["headless", "window"])
def test_final_frame_profile_report(tmp_path, window):
    if not os.environ.get("AT1_RETAIL_PLAYER") or not os.environ.get("AT1_INSTALLED_GAME_DATA"):
        pytest.skip("requires a built PLAYER and installed retail data")
    if window and not (os.name == "nt" or os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
        pytest.skip("requires a display for the window PLAYER")
    player = Path(os.environ["AT1_RETAIL_PLAYER"]).resolve(strict=True)
    install = Path(os.environ["AT1_INSTALLED_GAME_DATA"]).resolve(strict=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith(("AT1_", "PS2_"))}
    env.update(PS2_THREADS="1", PS2_NO_LIMIT="1", PS2_TIME="10,50", PS2_NO_WATCHDOG="1",
               SDL_AUDIODRIVER="dummy")
    if os.environ.get("AT1_TEST_SOFTWARE_ADAPTER") == "1":
        env["AT1_TEST_SOFTWARE_ADAPTER"] = "1"
    args = [player, install, "--rtc", "1660000000", "--frames", "60", "--user-data", tmp_path, "--no-record"]
    if window:
        args.append("--window")
    run = subprocess.run(args, env=env, capture_output=True, text=True, timeout=120)
    assert run.returncode == 0, run.stderr[-5000:]
    assert len(re.findall(r"^\[time\] frames 10-60: [0-9.]+ ms per frame \(render completion\)$",
                          run.stderr, re.MULTILINE)) == 1, run.stderr[-5000:]
