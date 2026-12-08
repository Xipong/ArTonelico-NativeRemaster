"""Observe the same two movie frames after continuous play and a checkpoint restart."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import struct
import sys

import pytest

TOOLS = Path(__file__).resolve().parents[2] / "tools"
sys.path.insert(0, str(TOOLS))
from native_state_layout import prepare_qa_resume, read_layout


def test_opening_read_survives_successive_machine_restores(tmp_path):
    if not os.environ.get("AT1_RETAIL_PLAYER") or not os.environ.get("AT1_QA_CARD"):
        pytest.skip("requires a retail PLAYER, installed game data and the opening route card")
    player = Path(os.environ["AT1_RETAIL_PLAYER"]).resolve(strict=True)
    install = Path(os.environ["AT1_INSTALLED_GAME_DATA"]).resolve(strict=True)
    source_card = Path(os.environ["AT1_QA_CARD"]).resolve(strict=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith(("AT1_", "PS2_"))}
    env.update(PS2_THREADS="1", PS2_PC_DEFAULT_CARD="1", PS2_NO_LIMIT="1", PS2_NO_WATCHDOG="1",
               PS2_PLAYER_LANGUAGE="japanese",
               PS2_RENDER_PERCENT="100", PS2_WINDOW_WIDTH="640", PS2_WINDOW_HEIGHT="360",
               XDG_CACHE_HOME=str(tmp_path / "cache"))
    if os.environ.get("AT1_TEST_SOFTWARE_ADAPTER") == "1":
        env["AT1_TEST_SOFTWARE_ADAPTER"] = "1"

    def play(name, previous, save_frame):
        folder = tmp_path / name
        folder.mkdir()
        checkpoint = folder / "pending.state"
        command = [player, install, "--rtc", "1660000000", "--frames", "150",
                   "--memcard", folder / "card.ps2", "--user-data", folder, "--no-record",
                   "--frames-dir", folder, "--frame-every", "0", "--frame-at", "107", "--frame-at", "150"]
        if previous:
            resume = prepare_qa_resume(previous, previous.parent / "card.ps2", folder, 150)
            command += ["--load-state", resume["owned_state"]]
        else:
            shutil.copyfile(source_card, folder / "card.ps2")
        if save_frame:
            command += ["--save-state", f"{save_frame}:{checkpoint}"]
        result = subprocess.run(command, env=env, capture_output=True, text=True, timeout=180)
        assert result.returncode == 0, result.stderr[-5000:]
        if save_frame:
            with checkpoint.open("rb") as stream:
                layout = read_layout(stream)
                assert layout.version == 61 and layout.frame == save_frame
                # Real retail CRI owns the active descriptor and the decoder
                # ring at each save, including a state loaded twice already.
                stream.seek(layout.ram_offset + 0x8E8418)
                descriptor = stream.read(20)
                assert descriptor[2] == 2
                assert struct.unpack_from("<III", descriptor, 8) == (1804251, 365, 0x0143AE80)
        stop = re.search(r"\[ee\] stopped after 150 frames, (\d+) cycles: frame limit reached", result.stderr)
        assert stop, result.stderr[-5000:]
        pictures = [hashlib.sha256((folder / f"frame_{f:05}.ppm").read_bytes()).digest() for f in (107, 150)]
        assert pictures[0] != pictures[1]
        return checkpoint, (stop.group(1), pictures)

    # The retail opening requests 365 sectors. It spans these three state
    # boundaries before CRI can publish the compressed bytes to the IPU.
    first, continuous = play("continuous", None, 103)
    second, restored = play("restore103", first, 104)
    assert restored == continuous
    third, restored = play("restore104", second, 105)
    assert restored == continuous
    assert play("restore105", third, None)[1] == continuous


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
