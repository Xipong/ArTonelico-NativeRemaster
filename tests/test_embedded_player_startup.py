"""Windows no-argument startup fixture with the production one-process planner."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

PROJECT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PROJECT / "tools"))
import program_image
import windows_toolchain as builder

CALLBACK = r"""
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <initializer_list>

namespace port {
int embedded_start(int(*)(int,char**), bool(*)(const std::filesystem::path &));
void complete_embedded_window(int) noexcept;
}
bool had_console = false;
unsigned startup_streams = 0;
bool explicit_handles = false;

int main() {
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    GetStartupInfoW(&startup);
    explicit_handles = (startup.dwFlags & STARTF_USESTDHANDLES) != 0;
    had_console = GetConsoleCP() != 0;
    for (const auto key : {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) {
        const HANDLE handle = GetStdHandle(key);
        if (handle && handle != INVALID_HANDLE_VALUE)
            ++startup_streams;
    }
    return port::embedded_start(+[](int argc, char **argv) {
        if (argc != 11 || std::strcmp(argv[4], "--window") ||
            std::strcmp(argv[10], "--widescreen") || std::getenv("PS2_TEST_INHERITED") ||
            std::getenv("PS2_PRESENT_CAPTURE_DIR") || std::getenv("PS2_PRESENT_CAPTURE_FRAMES"))
            return 33;
        const auto *width = std::getenv("PS2_WINDOW_WIDTH");
        const auto *height = std::getenv("PS2_WINDOW_HEIGHT");
        const auto *render = std::getenv("PS2_RENDER_PERCENT");
        const auto *steam = std::getenv("SteamAppId");
        if (!width || !height || !render || !steam)
            return 34;
        std::fprintf(stderr, "runtime PID=%lu window=%s x %s render=%s SteamAppId=%s\n",
                     GetCurrentProcessId(), width, height, render, steam);
        std::fprintf(stdout, "bootstrap: console=%d startup_streams=%u explicit_handles=%d\n",
                     had_console, startup_streams, explicit_handles);
        std::fflush(stdout);
        const auto card_lock = CreateFileW(L"launcher.lock", GENERIC_WRITE, FILE_SHARE_READ,
                                          nullptr, OPEN_EXISTING, 0, nullptr);
        if (card_lock != INVALID_HANDLE_VALUE) {
            CloseHandle(card_lock);
            return 35;
        }
        const int result = GetLastError() == ERROR_SHARING_VIOLATION ? 0 : 36;
        if (const auto *requested = std::getenv("AT1_TEST_THREADED_EXIT")) {
            const int code = result ? result : std::atoi(requested);
            std::fflush(nullptr);
            port::complete_embedded_window(code);
            port::complete_embedded_window(code);
            std::_Exit(code);
        }
        return result;
    }, nullptr);
}
"""

# A GUI parent without a console supplies neither flags nor standard handles,
# matching an Explorer invocation while leaving the user's desktop untouched.
EXPLORER_PEER = r"""
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <string>

struct WindowMatch {
    DWORD pid;
    HWND window = nullptr;
};

BOOL CALLBACK find_game(HWND window, LPARAM data) {
    auto &match = *reinterpret_cast<WindowMatch *>(data);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    wchar_t name[32]{};
    if (pid == match.pid && IsWindowVisible(window) && GetClassNameW(window, name, 32) &&
        std::wstring(name) == L"SDL_app") {
        match.window = window;
        return FALSE;
    }
    return TRUE;
}

int main() {
    if (GetConsoleCP() != 0)
        return 40;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    wchar_t exe[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!n || n == MAX_PATH)
        return 41;
    std::wstring path = exe;
    path.replace(path.find_last_of(L'\\') + 1, std::wstring::npos, L"ArTonelico.exe");
    wchar_t real_exe[MAX_PATH]{};
    const DWORD real_n = GetEnvironmentVariableW(L"AT1_TEST_REAL_GAME", real_exe, MAX_PATH);
    if (real_n >= MAX_PATH)
        return 45;
    if (real_n)
        path = real_exe;
    auto command = L"\"" + path + L"\"";
    if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, nullptr, &startup, &child))
        return 42;
    CloseHandle(child.hThread);
    WindowMatch match{child.dwProcessId};
    bool console = false;
    if (real_n) {
        const auto stop = GetTickCount64() + 40000;
        while (!match.window && GetTickCount64() < stop && WaitForSingleObject(child.hProcess, 50) == WAIT_TIMEOUT)
            EnumWindows(find_game, reinterpret_cast<LPARAM>(&match));
        if (match.window) {
            // An SDL game window with this PID proves the launch remained in-process.
            // AttachConsole fails if the process doesn't own or share a console.
            console = AttachConsole(child.dwProcessId) != FALSE;
            if (console)
                FreeConsole();
            Sleep(3000);
            PostMessageW(match.window, WM_CLOSE, 0, 0);
        }
    }
    if (WaitForSingleObject(child.hProcess, 20000) != WAIT_OBJECT_0) {
        TerminateProcess(child.hProcess, 43);
        WaitForSingleObject(child.hProcess, 5000);
    }
    DWORD result = 44;
    GetExitCodeProcess(child.hProcess, &result);
    CloseHandle(child.hProcess);
    std::printf("{\"pid\":%lu,\"exit_code\":%lu,\"owned_game_window\":%u,\"console\":%u}\n",
                child.dwProcessId, result, unsigned(match.window != nullptr), unsigned(console));
    return real_n && (!match.window || console) ? 46 : static_cast<int>(result);
}
"""


def compile_explorer_peer(work: Path, out: Path) -> Path:
    cxx = builder.require_compiler()
    source = work / "explorer-peer.cpp"
    source.write_text(EXPLORER_PEER)
    peer = work / "ExplorerPeer.exe"
    flags = [v for v in builder.FLAGS if v != "-municode"]
    subprocess.run([str(cxx), *flags, builder.winpath(source), "-luser32", "-o", builder.winpath(peer)],
                   check=True, env=builder.windows_env(out), timeout=60)
    return peer


def launch(exe: Path, work: Path, std: Path, args: list[str], environment: dict, timeout: int):
    config_path = work / "launch.json"
    command = [builder.powershell_command(),
               "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass",
               "-File", builder.winpath(PROJECT / "tools/windows_private_launch.ps1"),
               "-Config", builder.winpath(config_path)]
    settings = dict(executable=builder.winpath(exe), cwd=builder.winpath(work), timeout_seconds=timeout,
                    environment=environment, log=builder.winpath(std),
                    command_line=subprocess.list2cmdline([builder.winpath(exe), *args]))
    config_path.write_text(json.dumps(settings))
    result = subprocess.run(command, text=True, encoding="utf-8", errors="replace",
                            capture_output=True, timeout=timeout + 10)
    output = std.read_text() if std.exists() else ""
    return {"broker": result.stdout, "stdout": output, "stderr": result.stderr}


def run(layout: Path):
    cxx = builder.require_compiler()
    out = Path(os.environ["AGENT_OUT_DIR"])
    work = Path(os.environ["AGENT_OBJ_DIR"])
    game = work / "embedded player"
    assets = game / "game-data"
    config = game / "config"
    assets.mkdir(parents=True)
    config.mkdir()
    source = PROJECT / "game-data/boot.elf"
    for relative, content in program_image.split(source.read_bytes()).items():
        part = assets / relative
        part.parent.mkdir(parents=True, exist_ok=True)
        part.write_bytes(content)
    shutil.copy2(layout, assets / "disc.at1layout")
    shutil.copy2(PROJECT / "config/launcher-defaults.ini", config)
    callback = work / "game.cpp"
    callback.write_text(CALLBACK)
    exe = game / "ArTonelico.exe"
    compiler = [str(cxx), *(v for v in builder.FLAGS if v != "-municode"),
                *("-I" + builder.winpath(PROJECT / "upstream/runtime/core" / name)
                  for name in ("runtime/include", "runtime/src/render/gpu", "host")),
                "-DAT1_EMBEDDED_PLAYER", builder.winpath(PROJECT / "native/port_launcher.cpp"),
                builder.winpath(callback), "-lshell32", "-luser32",
                "-o", builder.winpath(exe)]
    subprocess.run(compiler, check=True, env=builder.windows_env(out), timeout=150)
    gui = builder.pe_info(exe)
    peer = compile_explorer_peer(game, out)
    assert builder.pe_info(peer)["subsystem"] == gui["subsystem"]
    env = {"SteamDeck": "1", "SteamAppId": "987654", "PS2_TEST_INHERITED": "1",
           "PS2_PRESENT_CAPTURE_DIR": "unexpected", "PS2_PRESENT_CAPTURE_FRAMES": "123"}

    proof = {"scope": "production bootstrap with a synthetic game callback, no retail run",
             "pe": gui, "cases": {}}
    try:
        for name, args in (("validate", ["--validate"]), ("dry-run", ["--dry-run"]),
                           ("no-args", []), ("invalid-argument", ["--invalid"])):
            std = out / (name + ".stdout")
            case = launch(exe, work, std, args, env, 40)
            proof["cases"][name] = case
            status, payload = json.loads(case["broker"]), json.loads(case["stdout"])
            if name == "no-args":
                log_path = Path(subprocess.check_output(["wslpath", "-u", payload["log"]], text=True).strip())
                game_log = log_path.read_text()
                proof["cases"][name]["runtime_log"] = game_log
                assert f"runtime PID={status['pid']} window=1280 x 800 render=100 SteamAppId=987654" in game_log
                assert status["child_exit_code"] == 0 and payload["ok"] and payload["launched"]
            elif name == "invalid-argument":
                assert status["child_exit_code"] == 2 and "unknown argument" in payload["error"]
            else:
                assert status["child_exit_code"] == 0 and payload["ok"] and not payload["launched"]
                assert payload["program_image"] == builder.winpath(assets / program_image.MEMORY)
                assert payload["elf_bytes"] == source.stat().st_size
                assert payload["bytes_read"] == sum((assets / path).stat().st_size for path in program_image.PATHS)
                assert "boot_elf" not in payload and not (assets / "boot.elf").exists()
                assert not (game / "user-data").exists()
                if name == "dry-run":
                    assert "PS2_PRESENT_CAPTURE_DIR" not in payload["environment"]
                    assert "PS2_PRESENT_CAPTURE_FRAMES" not in payload["environment"]
        for code in (0, 7):
            name = f"threaded-exit-{code}"
            case = launch(exe, work, out / (name + ".stdout"), [], dict(env, AT1_TEST_THREADED_EXIT=str(code)), 40)
            proof["cases"][name] = case
            status, payload = json.loads(case["broker"]), json.loads(case["stdout"])
            assert status["child_exit_code"] == payload["child_exit_code"] == code
            log_path = Path(subprocess.check_output(["wslpath", "-u", payload["log"]], text=True).strip())
            assert f"runtime PID={status['pid']}" in log_path.read_text()

        staged_data = game / "Данные игрока"
        captures = staged_data / "Кадры с пробелом"
        captures.mkdir(parents=True)
        common = ["--dry-run", "--user-data", builder.winpath(staged_data)]
        cap_dir = ["--present-dir", builder.winpath(captures)]
        limit = ["--frames", "109"]
        frame = ["--present-frame", "7"]
        closing = ["--snapshot", builder.winpath(captures / "closing.ppm")]
        cases = {
            "present-plan": (limit + ["--present-frame", "109"] + frame + cap_dir + closing, None),
            "present-unpaired": (limit + frame, "must be used together"),
            "present-unbounded": (frame + cap_dir, "requires --frames"),
            "present-beyond-limit": (limit + ["--present-frame", "110"] + cap_dir, "within --frames"),
            "present-outside-data": (limit + frame + ["--present-dir", builder.winpath(game)],
                                     "must be inside user-data"),
            "present-duplicate": (limit + frame + frame + cap_dir, "duplicate --present-frame"),
            "present-snapshot-conflict": (limit + frame + cap_dir +
                                          ["--snapshot", builder.winpath(captures / "present_00007.ppm")], "distinct targets"),
        }
        occupied = captures / "present_00108.ppm"
        occupied.write_bytes(b"keep original")
        cases["present-existing-output"] = (limit + ["--present-frame", "108"] + cap_dir, "refusing to overwrite")
        for name, (args, error) in cases.items():
            case = launch(exe, work, out / (name + ".stdout"), common + args, env, 40)
            proof["cases"][name] = case
            status, payload = json.loads(case["broker"]), json.loads(case["stdout"])
            if error:
                assert status["child_exit_code"] == 2 and error in payload["error"], (name, status, payload)
            else:
                assert status["child_exit_code"] == 0 and not payload["launched"]
                outputs = payload["environment"]
                assert outputs["PS2_PRESENT_CAPTURE_FRAMES"] == "7,109"
                assert outputs["PS2_PRESENT_CAPTURE_DIR"] == builder.winpath(captures)
                assert outputs["PS2_NATIVE_SNAPSHOT"] == builder.winpath(captures / "closing.ppm")
        assert list(captures.iterdir()) == [occupied] and occupied.read_bytes() == b"keep original"
        assert sorted(path.name for path in staged_data.iterdir()) == [captures.name]
        seen_logs = set((game / "user-data" / "logs").glob("launcher-*.log"))
        std = out / "explorer-peer.stdout"
        case = launch(peer, work, std, [], env, 40)
        cases = proof["cases"]
        cases["explorer-equivalent"] = case
        status, payload = json.loads(case["broker"]), json.loads(case["stdout"])
        assert status["child_exit_code"] == 0 and payload["exit_code"] == 0
        game_log, = set((game / "user-data" / "logs").glob("launcher-*.log")) - seen_logs
        runtime_log = game_log.read_text()
        cases["explorer-equivalent"]["runtime_log"] = runtime_log
        assert f"runtime PID={payload['pid']} window=1280 x 800 render=100 SteamAppId=987654" in runtime_log
        assert "bootstrap: console=0 startup_streams=0 explicit_handles=0" in runtime_log
        proof["passed"] = True
        proof["exe_sha256"] = hashlib.sha256(exe.read_bytes()).hexdigest()
        print("embedded Windows GUI startup, threaded exit JSON, bounded present capture, same PID and Deck env PASS")
    finally:
        (out / "startup-proof.json").write_text(json.dumps(proof, indent=2) + "\n")


def probe_player(exe: Path):
    with exe.open("rb") as pe:
        pe.seek(0x3C)
        (header,) = struct.unpack("<I", pe.read(4))
        pe.seek(header)
        assert pe.read(4) == b"PE\0\0"
        pe.seek(header + 24 + 68)
        (subsystem,) = struct.unpack("<H", pe.read(2))
    assert subsystem == 2, "installed ArTonelico.exe must use IMAGE_SUBSYSTEM_WINDOWS_GUI"
    out = Path(os.environ["AGENT_OUT_DIR"])
    work = Path(os.environ["AGENT_OBJ_DIR"])
    peer = compile_explorer_peer(work, out)
    env = {"AT1_TEST_REAL_GAME": builder.winpath(exe)}
    case = launch(peer, work, out / "explorer-peer.stdout", [], env, 70)
    proof = {"scope": "installed retail game, Explorer-equivalent zero-argument launch", "case": case,
             "pe_subsystem": subsystem, "exe_sha256": hashlib.sha256(exe.read_bytes()).hexdigest()}
    try:
        status, payload = json.loads(case["broker"]), json.loads(case["stdout"])
        assert status["child_exit_code"] == 0 and payload["exit_code"] == 0
        assert payload["owned_game_window"] and not payload["console"]
        proof["passed"] = True
        print("Explorer-equivalent retail game startup, same PID SDL window, no console and clean close PASS")
    finally:
        (out / "startup-proof.json").write_text(json.dumps(proof, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--layout", type=Path, help="run the production planner against a synthetic game callback")
    mode.add_argument("--player", type=Path, help="start and close this isolated installed player's ArTonelico.exe")
    args = parser.parse_args()
    run(args.layout) if args.layout else probe_player(args.player)
