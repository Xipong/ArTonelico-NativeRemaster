"""Retail PLAYER mouse acceptance through a private, real X11 window.

The test owns only input events and screenshot oracles. No guest RAM writes,
manual presentation acknowledgements, selector calls or replacement renderers.
"""
from contextlib import contextmanager
import json
import os
from pathlib import Path
import re
import select
import shutil
import subprocess
import sys
import time

import pytest
from PIL import Image, ImageChops, ImageGrab, ImageStat

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from native_state_layout import prepare_qa_resume

# Actions and observable behavior are fixed by the tests, not by the route
# recording. A private fixture supplies only authored coordinates and pixels.
TITLE = (
    ("outside", "click", False),
    ("start", "click", True),
    ("hover_options", "move", True),
    ("open_options", "click", True),
)
ROUTES = {
    "title-classic": TITLE,
    "title-wide": TITLE,
    "dialogue": (
        ("outside", "click", False), ("right_button", "right", False),
        ("advance", "click", True), ("next_balloon_stays", "wait", False),
    ),
    "choice": (
        ("outside", "click", False), ("hover_row", "move", True),
        ("select_row", "click", True),
    ),
    "field": (
        ("walk", "click", True), ("stop", "right", True),
        ("stopped", "wait", False),
    ),
    "battle": (
        ("outside", "click", False), ("attack", "click", True),
        ("target_and_damage", "click", True),
    ),
    "items": (
        ("outside", "click", False), ("hover_row", "move", True),
        ("open_item", "click", True), ("use_item", "click", True),
        ("select_target", "click", True),
    ),
    "shop": (
        ("hover_row", "move", True), ("scroll", "wheel_down", True),
        ("select_item", "click", True), ("cancel", "right", True),
    ),
    "settings": (
        ("hover_row", "move", True), ("wheel", "wheel_up", True),
        ("volume_drag", "drag", True), ("apply", "click", True),
        ("back", "right", True),
    ),
}


def private_file(folder, name):
    path = (folder / name).resolve(strict=True)
    path.relative_to(folder.resolve())
    assert path.is_file(), path
    return path


def terminate(proc):
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)


@contextmanager
def private_display(work):
    with (work / "xvfb.log").open("wb") as log:
        proc = subprocess.Popen(
            ["Xvfb", "-displayfd", "1", "-nolisten", "tcp", "-noreset",
             "-screen", "0", "1600x1000x24"],
            stdout=subprocess.PIPE, stderr=log,
        )
        try:
            assert select.select([proc.stdout], [], [], 15)[0], "Xvfb startup timed out"
            number = proc.stdout.readline().strip()
            assert number.isdigit() and proc.poll() is None, "Xvfb did not allocate a display"
            env = {k: v for k, v in os.environ.items()
                   if not k.startswith(("AT1_", "PS2_", "SDL_"))
                   and k not in ("DISPLAY", "XAUTHORITY", "WAYLAND_DISPLAY")}
            env.update(DISPLAY=":" + number.decode("ascii"), SDL_VIDEODRIVER="x11",
                       SDL_AUDIODRIVER="dummy", PS2_PRESENT_FPS="60",
                       PS2_NO_LIMIT="0", PS2_RENDER_PERCENT="100", PS2_FULLSCREEN="0")
            if os.getenv("AT1_TEST_SOFTWARE_ADAPTER") == "1":
                env["AT1_TEST_SOFTWARE_ADAPTER"] = "1"
            for name in ("XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME"):
                folder = work / name.lower()
                folder.mkdir()
                env[name] = str(folder)
            yield env
        finally:
            terminate(proc)


class Window:
    def __init__(self, process, env, size, work):
        self.process, self.env, self.size, self.work = process, env, size, work
        deadline = time.monotonic() + 120
        while time.monotonic() < deadline:
            self.alive()
            found = self.command("search", "--onlyvisible", "--pid", process.pid, check=False)
            ids = found.stdout.split()
            if found.returncode == 0 and len(ids) == 1:
                self.id = ids[0]
                try:
                    self.bounds()
                    break
                except (AssertionError, subprocess.CalledProcessError):
                    pass
            time.sleep(.1)
        else:
            pytest.fail("No unique visible PLAYER window with the fixture's client size")
        self.command("windowfocus", "--sync", self.id)

    def alive(self):
        assert self.process.poll() is None, (
            f"PLAYER exited with {self.process.returncode}; see {self.work / 'player.log'}"
        )

    def command(self, *args, check=True):
        return subprocess.run(
            ["xdotool", *map(str, args)], env=self.env, check=check,
            capture_output=True, text=True, timeout=10,
        )

    def bounds(self):
        result = self.command("getwindowgeometry", "--shell", self.id)
        geometry = dict(line.split("=", 1) for line in result.stdout.splitlines() if "=" in line)
        x, y = int(geometry["X"]), int(geometry["Y"])
        w, h = int(geometry["WIDTH"]), int(geometry["HEIGHT"])
        assert [w, h] == self.size, (w, h, self.size)
        assert 0 <= x <= 1600-w and 0 <= y <= 1000-h, "client not wholly on private display"
        return (x, y, x+w, y+h)

    def screenshot(self):
        self.alive()
        assert self.command("getwindowfocus").stdout.strip() == self.id, "PLAYER lost focus"
        return ImageGrab.grab(bbox=self.bounds(), xdisplay=self.env["DISPLAY"]).convert("RGB")

    def point(self, xy):
        assert len(xy) == 2 and all(type(v) is int for v in xy), xy
        assert 0 <= xy[0] < self.size[0] and 0 <= xy[1] < self.size[1], xy
        return ("mousemove", "--window", self.id, *xy)

    def act(self, kind, step):
        self.alive()
        assert self.command("getwindowfocus").stdout.strip() == self.id
        if kind == "wait":
            return
        if kind == "key":
            self.command("key", step["key"])
            return
        move = self.point(step["point"])
        if kind == "move":
            self.command(*move)
        elif kind == "drag":
            end = self.point(step["end"])
            self.command(*move, "mousedown", 1)
            try:
                self.command("sleep", ".1", *end, "sleep", ".1")
            finally:
                self.command("mouseup", 1)
        else:
            self.command(*move, "click",
                         {"click": 1, "right": 3, "wheel_up": 4, "wheel_down": 5}[kind])


def patches(folder, items, size):
    assert isinstance(items, list) and items, "nonempty independent pixel oracle required"
    result = []
    for item in items:
        box = item["box"]
        assert len(box) == 4 and all(type(v) is int for v in box), box
        x, y, right, bottom = box
        assert 0 <= x < right <= size[0] and 0 <= y < bottom <= size[1], box
        with Image.open(private_file(folder, item["png"])) as image:
            reference = image.convert("RGB")
        assert reference.size == (right-x, bottom-y), "reference must be a client crop"
        rms = item.get("rms", 0)
        assert 0 <= rms <= 8, "use a discriminating crop, not a loose threshold"
        result.append((tuple(box), reference, rms))
    return result


def matches(image, reference):
    return all(max(ImageStat.Stat(ImageChops.difference(image.crop(box), pixels)).rms) <= rms
               for box, pixels, rms in reference)


def wait_for(window, reference, timeout, label, stable=.2):
    deadline = time.monotonic() + timeout
    since = None
    while time.monotonic() < deadline:
        shot = window.screenshot()
        if matches(shot, reference):
            since = since if since is not None else time.monotonic()
            if time.monotonic() - since >= stable:
                return shot
        else:
            since = None
        time.sleep(.04)
    shot.save(window.work / f"{label}-timeout.png")
    pytest.fail(f"{label}: expected displayed pixels never settled")


def exercise(window, folder, name, kind, changes, step):
    before = patches(folder, step["before"], window.size)
    after = patches(folder, step["after"], window.size) if changes else before
    timeout = step.get("timeout", 30)
    assert 1 <= timeout <= 120
    # A moving field actor is a transient witness, not a settled menu.
    stable = 0 if name in ("walk", "stop") else .2
    initial = wait_for(window, before, timeout, name + "-before", stable)
    initial.save(window.work / f"{name}-before.png")
    if changes:
        assert not matches(initial, after), f"{name}: result already present before input"
    window.act(kind, step)
    if changes:
        result = wait_for(window, after, timeout, name + "-after",
                          0 if name == "walk" else .2)
    else:
        deadline = time.monotonic() + 1
        while time.monotonic() < deadline:
            result = window.screenshot()
            if not matches(result, before):
                result.save(window.work / f"{name}-unexpected.png")
                pytest.fail(f"{name}: rejected/idle input changed the observed region")
            time.sleep(.04)
    result.save(window.work / f"{name}-after.png")


@pytest.mark.parametrize("route", ROUTES)
def test_player_mouse_e2e(route, tmp_path):
    fixture_root = os.getenv("AT1_MOUSE_E2E_FIXTURES")
    if not fixture_root:
        if os.getenv("AT1_MOUSE_E2E_REQUIRED") == "1":
            pytest.fail("AT1_MOUSE_E2E_FIXTURES is required for mouse acceptance")
        pytest.skip("set AT1_MOUSE_E2E_FIXTURES to the independent retail mouse route fixtures")
    assert sys.platform.startswith("linux"), "this driver requires Linux/X11"
    for executable in ("Xvfb", "xdotool"):
        assert shutil.which(executable), f"missing required {executable}"
    player, install = (Path(os.environ[name]).resolve(strict=True)
                       for name in ("AT1_RETAIL_PLAYER", "AT1_INSTALLED_GAME_DATA"))
    folder = (Path(fixture_root) / route).resolve(strict=True)
    data = json.loads(private_file(folder, "route.json").read_text(encoding="utf-8"))
    assert re.fullmatch(r"[a-f0-9]{40}", data["reference_revision"])
    size = data["size"]
    assert len(size) == 2 and all(type(v) is int for v in size)
    assert 640 <= size[0] <= 1600 and 480 <= size[1] <= 1000
    wide = data.get("widescreen", False)
    assert type(wide) is bool
    if route.startswith("title-"):
        assert wide == (route == "title-wide")
        assert "state" not in data, "title tests must cold boot"
        assert size[0] * 3 > size[1] * 4, "title tests require a wide client"
        if not wide:
            x, y = data["steps"]["outside"]["point"]
            margin = (size[0] - size[1] * 4 / 3) / 2
            assert x < margin or x >= size[0] - margin, "classic miss must hit a side bar"
    assert not (wide and "state" in data), "wide route must cold boot (retail state restriction)"
    steps = data["steps"]
    assert set(steps) == {name for name, _, _ in ROUTES[route]}, "incomplete route fixture"

    user = tmp_path / "profile"
    user.mkdir()
    card = private_file(folder, data["card"])
    args = [str(player), str(install), "--window", "--rtc", "1660000000",
            "--no-record", "--user-data", str(user), "--memcard", str(user / "card.ps2")]
    if wide:
        args.append("--widescreen")
    if "state" in data:
        prepare_qa_resume(private_file(folder, data["state"]), card, user, 2**31-1)
        args.extend(("--load-state", str(user / "resume.state")))
    else:
        shutil.copyfile(card, user / "card.ps2")

    with private_display(tmp_path) as env:
        env.update(PS2_WINDOW_WIDTH=str(size[0]), PS2_WINDOW_HEIGHT=str(size[1]))
        with (tmp_path / "player.log").open("wb") as log:
            process = subprocess.Popen(args, cwd=user, env=env, stdout=log, stderr=subprocess.STDOUT)
            try:
                window = Window(process, env, size, tmp_path)
                for index, step in enumerate(data.get("setup", [])):
                    # Optional visible keyboard navigation to reach a scenario.
                    exercise(window, folder, f"setup-{index}", "key", True, step)
                for name, kind, changes in ROUTES[route]:
                    exercise(window, folder, name, kind, changes, steps[name])
                if route == "settings":
                    persisted = data["persisted"]
                    text = private_file(user, persisted["file"]).read_text(encoding="utf-8")
                    assert persisted["line"] in text.splitlines(), "applied setting not persisted"
                window.alive()
            finally:
                terminate(process)
