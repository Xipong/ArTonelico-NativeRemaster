"""Observe the same two movie frames after continuous play and a checkpoint restart."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

import pytest

TOOLS = Path(__file__).resolve().parents[2] / "tools"
sys.path.insert(0, str(TOOLS))
from native_state_layout import prepare_qa_resume


def test_movie_checkpoint_reproduces_continuous_play(tmp_path):
    names = ("AT1_RETAIL_PLAYER", "AT1_INSTALLED_GAME_DATA", "AT1_RETAIL_MOVIE_STATE", "AT1_RETAIL_MOVIE_CARD")
    if not any(os.environ.get(name) for name in names[2:]):
        pytest.skip("supply the retail movie checkpoint at EE 9600 and its card")
    assert all(os.environ.get(name) for name in names), f"movie checkpoint requires {', '.join(names)}"
    player, install, state, card = [Path(os.environ[name]).resolve(strict=True) for name in names]
    env = {k: v for k, v in os.environ.items() if not k.startswith(("AT1_", "PS2_"))}
    env.update(PS2_PC_DEFAULT_CARD="1", PS2_PRESENT_FPS="60", PS2_RENDER_PERCENT="100",
               AT1_NATIVE_MUSIC_TRACE="1", XDG_CACHE_HOME=str(tmp_path / "cache"))
    if os.environ.get("AT1_TEST_SOFTWARE_ADAPTER") == "1":
        env["AT1_TEST_SOFTWARE_ADAPTER"] = "1"

    def play(folder, source_state, source_card, frame, *extra):
        folder.mkdir()
        resume = prepare_qa_resume(source_state, source_card, folder, 9727)
        assert resume["loaded_frame"] == frame
        command = [player, install, "--rtc", "1660000000", "--frames", "9727", "--load-state", resume["owned_state"],
                   "--memcard", resume["owned_card"], "--user-data", folder, "--no-record", "--frames-dir", folder,
                   "--frame-every", "0", "--frame-at", "9720", "--frame-at", "9727", "--press", "9702:circle:5", *extra]
        with (folder / "player.log").open("w") as log:
            result = subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=300)
        assert result.returncode == 0, (folder / "player.log").read_text(errors="replace")[-5000:]
        trace = folder / "diagnostics/native-music-trace.json"
        summary = subprocess.check_output([sys.executable, TOOLS / "summarize_music_trace.py", trace], timeout=20)
        assert json.loads(summary)["timeline_snapshots"] > 0
        images = []
        for ee in (9720, 9727):
            with (folder / f"frame_{ee:05}.ppm").open("rb") as image:
                assert image.readline().strip() == b"P6"
                width, height = map(int, image.readline().split())
                assert width > 0 and height > 0
                assert image.readline().strip() == b"255"
                rgb = image.read()
                assert len(rgb) == width * height * 3
                images.append((width, height, hashlib.sha256(rgb).digest()))
        return images

    checkpoint = tmp_path / "ee9672.state"
    reference = play(tmp_path / "continuous", state, card, 9600, "--press", "9648:circle:5",
                     "--save-state", f"9672:{checkpoint}")
    assert reference[0] != reference[1]
    restored = play(tmp_path / "restored", checkpoint, tmp_path / "continuous/card.ps2", 9672)
    assert restored == reference
