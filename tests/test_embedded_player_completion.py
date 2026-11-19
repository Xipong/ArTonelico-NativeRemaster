"""Run the production completion owner with observable Win32 output sinks."""
from pathlib import Path
import os
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def test_explorer_and_threaded_failures_are_reported_once(tmp_path):
    source = (ROOT / "native/port_launcher.cpp").read_text()
    begin = source.index("struct EmbeddedCompletion {")
    end = source.index("\nint invoke_game(", begin)
    harness = r'''
#include <cassert>
#include <cstdint>
#include <string>
using W = std::wstring;
using HANDLE = void *;
using DWORD = std::uint32_t;
static const HANDLE INVALID_HANDLE_VALUE = reinterpret_cast<HANDLE>(-1);
constexpr unsigned MB_OK = 0, MB_ICONERROR = 16;
int reports = 0, dialogs = 0;
std::string report;
W dialog;
W wide(const std::string &text) { return W(text.begin(), text.end()); }
std::string json(const W &) { return "\"log\""; }
void output(const std::string &text, HANDLE handle) {
    assert(handle && handle != INVALID_HANDLE_VALUE);
    ++reports; report = text;
}
int MessageBoxW(void *, const wchar_t *message, const wchar_t *title, unsigned flags) {
    assert(W(title) == L"Ar tonelico" && flags == (MB_OK | MB_ICONERROR));
    ++dialogs; dialog = message; return 0;
}
// PRODUCTION_COMPLETION
int main() {
    const W log = L"C:/Player/Сохранения/logs/startup.log";
    EmbeddedCompletion explorer{nullptr, log, true};
    explorer.publish(1);
    assert(dialogs == 1 && reports == 0);
    assert(dialog.find(log) != W::npos && dialog.find(L"Exit code: 1") != W::npos);
    explorer.publish(2);
    assert(dialogs == 1);

    EmbeddedCompletion cli{reinterpret_cast<HANDLE>(1), log, false};
    cli.publish(2, "native GPU could not initialize");
    assert(dialogs == 1 && reports == 1);
    assert(report.find("\"ok\":false") != std::string::npos);
    assert(report.find("\"child_exit_code\":2") != std::string::npos);

    EmbeddedCompletion successful{nullptr, log, true};
    successful.publish(0);
    assert(dialogs == 1 && reports == 1);
    EmbeddedCompletion exception{INVALID_HANDLE_VALUE, log, true};
    exception.publish(2, "native GPU could not initialize");
    assert(dialogs == 2 && reports == 1);
    assert(dialog.find(L"native GPU could not initialize") != W::npos);
    assert(dialog.find(log) != W::npos);

    EmbeddedCompletion threaded{nullptr, log, true};
    active_completion = &threaded;
    complete_embedded_window(7);
    complete_embedded_window(7);
    threaded.publish(7);
    assert(dialogs == 3 && reports == 1);
    assert(dialog.find(L"Exit code: 7") != W::npos);
    active_completion = nullptr;
    complete_embedded_window(9);
    assert(dialogs == 3 && reports == 1);
}
'''.replace("// PRODUCTION_COMPLETION", source[begin:end])
    cpp, exe = tmp_path / "completion.cpp", tmp_path / "completion"
    cpp.write_text(harness)
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
                    str(cpp), "-o", str(exe)], check=True, timeout=60)
    subprocess.run([str(exe)], check=True, timeout=15,
                   env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
