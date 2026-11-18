"""Windows no-argument startup fixture with the production one-process planner."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

PROJECT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PROJECT / "tools"))
import build_launcher as builder

CALLBACK = r"""
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

namespace port { int embedded_start(int(*)(int,char**)); }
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
        if (argc != 10 || std::strcmp(argv[4], "--window") || std::getenv("PS2_TEST_INHERITED"))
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
        return GetLastError() == ERROR_SHARING_VIOLATION ? 0 : 36;
    });
}
"""

# A GUI parent without a console supplies neither flags nor standard handles,
# matching an Explorer invocation while leaving the user's desktop untouched.
EXPLORER_PEER = r"""
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <string>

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
    auto command = L"\""+ path + L"\"";
    if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, nullptr, &startup, &child))
        return 42;
    CloseHandle(child.hThread);
    if (WaitForSingleObject(child.hProcess, 30000) != WAIT_OBJECT_0) {
        TerminateProcess(child.hProcess, 43);
        WaitForSingleObject(child.hProcess, 5000);
    }
    DWORD result = 44;
    GetExitCodeProcess(child.hProcess, &result);
    CloseHandle(child.hProcess);
    std::printf("{\"pid\":%lu,\"exit_code\":%lu}\n", child.dwProcessId, result);
    return static_cast<int>(result);
}
"""


def run(layout: Path):
    out = Path(os.environ["AGENT_OUT_DIR"])
    work = Path(os.environ["AGENT_OBJ_DIR"])
    game = work / "embedded player"
    assets = game / "game-data"
    config = game / "config"
    assets.mkdir(parents=True)
    config.mkdir()
    shutil.copy2(PROJECT / "game-data/boot.elf", assets)
    shutil.copy2(layout, assets / "disc.at1layout")
    shutil.copy2(PROJECT / "config/launcher-defaults.ini", config)
    callback = work / "game.cpp"
    callback.write_text(CALLBACK)
    exe = game / "ArTonelico.exe"
    compiler = [str(builder.DEFAULT_CXX), *(v for v in builder.FLAGS if v != "-municode"),
                "-DAT1_EMBEDDED_PLAYER", builder.winpath(PROJECT / "native/port_launcher.cpp"),
                builder.winpath(callback), "-lbcrypt", "-lshell32", "-luser32",
                "-o", builder.winpath(exe)]
    subprocess.run(compiler, check=True, env=builder.windows_env(out), timeout=150)
    gui = builder.pe_info(exe)
    peer_source = work / "explorer-peer.cpp"
    peer_source.write_text(EXPLORER_PEER)
    peer = game / "ExplorerPeer.exe"
    flags = [v for v in builder.FLAGS if v != "-municode"]
    subprocess.run([str(builder.DEFAULT_CXX), *flags, builder.winpath(peer_source), "-o", builder.winpath(peer)],
                   check=True, env=builder.windows_env(out), timeout=60)
    assert builder.pe_info(peer)["subsystem"] == gui["subsystem"]

    config_path = work / "launch.json"
    launcher = PROJECT / "tools/windows_private_launch.ps1"
    command = ["/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe",
               "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass",
               "-File", builder.winpath(launcher), "-Config", builder.winpath(config_path)]
    settings = dict(executable=builder.winpath(exe), cwd=builder.winpath(work), timeout_seconds=40,
                    environment={"SteamDeck": "1", "SteamAppId": "987654", "PS2_TEST_INHERITED": "1"})
    proof = {"scope": "production bootstrap with a synthetic game callback, no retail run",
             "pe": gui, "cases": {}}
    try:
        for name, args in (("validate", ["--validate"]), ("dry-run", ["--dry-run"]),
                           ("no-args", []), ("retired-frontend", ["--frontend"])):
            std = out / (name + ".stdout")
            settings.update(log=builder.winpath(std),
                            command_line=subprocess.list2cmdline([builder.winpath(exe), *args]))
            config_path.write_text(json.dumps(settings))
            result = subprocess.run(command, text=True, capture_output=True, timeout=45)
            output = std.read_text() if std.exists() else ""
            proof["cases"][name] = {"broker": result.stdout, "stdout": output, "stderr": result.stderr}
            status = json.loads(result.stdout)
            payload = json.loads(output)
            if name == "no-args":
                log_path = Path(subprocess.check_output(["wslpath", "-u", payload["log"]], text=True).strip())
                game_log = log_path.read_text()
                proof["cases"][name]["runtime_log"] = game_log
                assert f"runtime PID={status['pid']} window=1280 x 800 render=100 SteamAppId=987654" in game_log
                assert status["child_exit_code"] == 0 and payload["ok"] and payload["launched"]
            elif name == "retired-frontend":
                assert status["child_exit_code"] == 2 and "--frontend was removed" in payload["error"]
            else:
                assert status["child_exit_code"] == 0 and payload["ok"] and not payload["launched"]
                assert not (game / "user-data").exists()
        seen_logs = set((game / "user-data" / "logs").glob("launcher-*.log"))
        std = out / "explorer-peer.stdout"
        settings.update(executable=builder.winpath(peer), log=builder.winpath(std),
                        command_line=subprocess.list2cmdline([builder.winpath(peer)]))
        config_path.write_text(json.dumps(settings))
        result = subprocess.run(command, text=True, capture_output=True, timeout=45)
        output = std.read_text()
        cases = proof["cases"]
        cases["explorer-equivalent"] = {"broker": result.stdout, "stdout": output, "stderr": result.stderr}
        status, payload = json.loads(result.stdout), json.loads(output)
        assert status["child_exit_code"] == 0 and payload["exit_code"] == 0
        game_log, = set((game / "user-data" / "logs").glob("launcher-*.log")) - seen_logs
        runtime_log = game_log.read_text()
        cases["explorer-equivalent"]["runtime_log"] = runtime_log
        assert f"runtime PID={payload['pid']} window=1280 x 800 render=100 SteamAppId=987654" in runtime_log
        assert "bootstrap: console=0 startup_streams=0 explicit_handles=0" in runtime_log
        proof["passed"] = True
        proof["exe_sha256"] = hashlib.sha256(exe.read_bytes()).hexdigest()
        print("embedded Windows GUI startup, no console or redirected JSON, same PID, Deck env and retired frontend PASS")
    finally:
        (out / "startup-proof.json").write_text(json.dumps(proof, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--layout", type=Path, required=True)
    run(parser.parse_args().layout)
