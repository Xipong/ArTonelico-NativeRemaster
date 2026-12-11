#!/usr/bin/env python3
"""Run an ordinary retail route with passive demand observation, never as an FPS benchmark.

The supplied route runner contributes authenticated inputs and private X11/audio
services only. Source captures, plane exports, fixed image/audio schedules and
tail tracing are absent. One optional external X11 screenshot reads a drawable
already presented by the game, without making a native source pixel consumer.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import fcntl
import importlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import threading
import time

from summarize import summarize


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def external_picture(folder, env, stopped, frontier):
    picture = folder / "external-route.png"
    while not stopped.wait(.05):
        path = folder / "frame.log"
        if not path.exists():
            continue
        lines = path.read_text().splitlines()
        if len(lines) < 2:
            continue
        observed = int(lines[-1].split()[0])
        if observed < frontier:
            continue
        before = time.monotonic_ns()
        result = subprocess.run(["import", "-window", "root", str(picture)], env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10)
        return {"file": picture.name, "ee_frontier_from_frame_log": observed,
                "external_begin_ns": before, "external_end_ns": time.monotonic_ns(),
                "exit_code": result.returncode, "stderr": result.stderr.decode(errors="replace"),
                "exact_displayed_source": False,
                "scope": "external X11 root screenshot; no native source resolve, replay, capture or scheduler hold"}
    return {"file": None, "failure": "route ended before external screenshot frontier was observed"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("repo", "route-runner", "build", "observer-manifest", "game-data", "card", "out", "runtime-env"):
        parser.add_argument("--"+name, type=Path, required=True)
    parser.add_argument("--generated", type=Path)
    parser.add_argument("--cpu-affinity", default="0,1,2,3,4")
    parser.add_argument("--timeout", type=int, default=900)
    parser.add_argument("--lock", type=Path, required=True)
    parser.add_argument("--screenshot-frontier", type=int, default=2160)
    args = parser.parse_args()
    for name, value in vars(args).items():
        if isinstance(value, Path):
            setattr(args, name, value.resolve())
    if args.timeout <= 0 or args.out.exists():
        parser.error("Use a new output directory and a positive timeout")
    affinity = {int(value) for value in args.cpu_affinity.split(",")}
    if not affinity or not affinity <= os.sched_getaffinity(0):
        parser.error("Select available CPU affinity indices")
    os.sched_setaffinity(0, affinity)
    route = load_module("source_demand_route", args.route_runner)
    sys.path[:0] = [str(args.repo / "tools/retail_workload"), str(args.repo / "tools")]
    retail = importlib.import_module("run")
    probe = importlib.import_module("probe_portable")
    build = retail.checked_build(args.build)
    manifest = json.loads(args.observer_manifest.read_text())
    diagnostic = build.get("source_demand_diagnostic", {})
    if diagnostic.get("observer_manifest_sha256") != route.sha(args.observer_manifest):
        raise ValueError("Build receipt does not bind this passive source-demand overlay")
    if manifest.get("observer") != "source-demand-v1":
        raise ValueError("Unsupported passive observer contract")
    if route.sha(args.card) != route.CARD_SHA or args.card.stat().st_size != 8650752:
        raise ValueError("Retail route card differs from the original authenticated input")
    args.out.mkdir(parents=True)
    user, cache = args.out / "user", args.out / "cache"
    user.mkdir();cache.mkdir()
    shutil.copyfile(args.card, user / "card.ps2")
    shutil.copyfile(__file__, args.out / "diagnostic-runner.py")
    shutil.copyfile(args.route_runner, args.out / "route-runner.py")
    shutil.copyfile(args.observer_manifest, args.out / "observer-manifest.json")
    files = retail.tree_files(args.game_data)
    route.write_json(args.out / "game-inputs.json", files)
    aot = route.validate_aot(args, build, retail, files)
    route.write_json(args.out / "aot-provenance.json", aot)
    # Import only known loader/driver locations from an existing invocation.
    # Never inherit its capture, replay, presentation or private service state.
    inherited = json.loads(args.runtime_env.read_text())["environment"]
    allowed = ("LD_LIBRARY_PATH", "VK_DRIVER_FILES", "VK_ICD_FILENAMES", "VK_LAYER_PATH")
    env = {key: value for key, value in os.environ.items()
           if not key.startswith(("AT1_", "PS2_", "PULSE_", "SDL_", "MESA_", "VK_", "LP_")) and key != "DISPLAY"}
    env.update({key: inherited[key] for key in allowed if key in inherited})
    env.update(LP_NUM_THREADS="4", PS2_NO_LIMIT="0", PS2_PRESENT_MODE="fifo", PS2_PRESENT_FPS="120",
        PS2_RENDER_PERCENT="100", PS2_WINDOW_WIDTH="640", PS2_WINDOW_HEIGHT="360",
        PS2_PC_DEFAULT_CARD="1", PS2_FRAME_LATENCY="0", PS2_FULLSCREEN="0", PS2_AUDIO_BUFFER="1024",
        PS2_AUDIO_BACKGROUND="play", PS2_MASTER_VOLUME="100", PS2_PLAYER_LANGUAGE="japanese",
        PS2_PLAYER_SETTINGS=str(user / "player-settings.ini"), PS2_NO_WATCHDOG="1",
        PS2_FRAME_LOG=str(args.out / "frame.log"), AT1_SOURCE_ACK_ROUTE="1", AT1_VISUAL_TIMING="1",
        AT1_SOURCE_DEMAND=f"1:{route.FRAMES}", AT1_VK_PIPELINE_CACHE="off",
        MESA_SHADER_CACHE_DIR=str(cache), XDG_CACHE_HOME=str(cache))
    if build.get("software_adapter_probe"):
        env["AT1_TEST_SOFTWARE_ADAPTER"] = "1"
    command = list(map(str, [args.build / "ps2run", args.game_data, "--window", "--widescreen",
        "--skip-title-opening", "--frames", route.FRAMES, "--rtc", route.ROUTE["rtc"],
        "--user-data", user, "--memcard", user / "card.ps2", "--record", args.out / "guest.inputs"]))
    for press in route.PRESSES:
        command += ["--press", press]
    receipt = {"schema": "at1-source-demand-ordinary-route-v1", "mode": "diagnostic-counts",
        "route": route.ROUTE, "build": build, "build_receipt_sha256": route.sha(args.build / "build-receipt.json"),
        "observer_manifest_sha256": route.sha(args.observer_manifest),
        "diagnostic_runner_sha256": route.sha(Path(__file__)), "route_runner_sha256": route.sha(args.route_runner),
        "source_card_sha256": route.sha(args.card), "game_inputs_sha256": route.sha(args.out / "game-inputs.json"),
        "aot_binding": aot, "cpu_affinity": sorted(affinity), "lp_num_threads": 4,
        "source_capture": False, "physical_planes": False, "tail_trace": False,
        "fixed_image_schedule": False, "fixed_audio_schedule": False, "gpu_timestamps": False,
        "shader_cache": "fresh diagnostic cache", "timing_claim": None,
        "scope": "ordinary authored route; counts and observed demand attribution, not an FPS or fixed-output performance comparison"}
    route.write_json(args.out / "run-receipt.json", receipt)
    with route.PrivateServers(args.out / "servers", env) as servers:
        env = servers.env
        route.write_json(args.out / "invocation.json", {"command": command, "environment": {
            key: value for key, value in env.items() if key.startswith(("AT1_", "PS2_", "PULSE_", "SDL_", "MESA_", "VK_", "LP_", "XDG_"))
            or key in ("DISPLAY", "LD_LIBRARY_PATH")}})
        with args.lock.open("a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            stopped = threading.Event()
            with ThreadPoolExecutor(max_workers=1) as readers:
                screenshot = readers.submit(external_picture, args.out, env, stopped, args.screenshot_frontier)
                try:
                    route.measure(command, env, args.out, servers, args.timeout)
                finally:
                    stopped.set()
                screenshot = screenshot.result()
    text = (args.out / "native.log").read_text(errors="replace")
    stats = probe.presentation_statistics(text)
    if (probe.native_failure_lines(text) or "Validation Error" in text or
            "[at1-vulkan-validation] ERROR:" in text or "[sys] unhandled" in text or
            "[pace] PS2_NO_LIMIT is set:" in text or stats.get("ee") != route.FRAMES or
            f"[ee] stopped after {route.FRAMES} frames" not in text or stats.get("failed") != 0):
        raise ValueError("Incomplete ordinary game route or native failure")
    forbidden = ("[present-capture]", "[qa-planes]", "[qa-direct-planes]", "[draw-frame]", "[at1-tail]", "[at1-gpu-queue]")
    if any(line.startswith(forbidden) for line in text.splitlines()):
        raise ValueError("Diagnostic unexpectedly created capture, plane, tail or GPU-query work")
    if probe.presentation_settings(text).get("requested_cap") != 120 or "[gpu] presenting with Fifo (" not in text:
        raise ValueError("Ordinary presentation settings differ from the route")
    if screenshot.get("exit_code") != 0:
        raise ValueError("External route screenshot failed: " + json.dumps(screenshot))
    screenshot["sha256"] = route.sha(args.out / screenshot["file"])
    demand = summarize(args.out / "native.log")
    route.write_json(args.out / "source-demand.json", demand)
    wsi = demand["drawable_discards"]
    if wsi["failed"] or wsi["acquired"] != wsi["presented"] + wsi["discarded"]:
        raise ValueError("Passive WSI accounting has unretired acquired drawables: " + json.dumps(wsi))
    result = {"status": "pass", "scope": receipt["scope"], "ee_frames": stats["ee"],
        "presentation_counts": {key: value for key, value in stats.items() if key in ("ee", "presents", "failed", "retired")},
        "guest": retail.guest_witness(args.out, route.FRAMES, route.FRAMES),
        "final_card_sha256": route.sha(user / "card.ps2"), "external_screenshot": screenshot,
        "passive_wsi_accounting": wsi,
        "source_demand_sha256": route.sha(args.out / "source-demand.json"),
        "timing_claim": None}
    route.write_json(args.out / "result.json", result)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
