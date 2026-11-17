from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def test_failed_save_preserves_failed_revert_and_retry(tmp_path):
    source = tmp_path / 'recovery.cpp'
    source.write_text(r'''
#include "settings.hpp"
#include <cassert>
int main(int argc, char **argv) {
    assert(argc == 2);
    host_settings::Session session;
    session.path = argv[1];
    at1_player_settings::atomic_ini(session.path, at1_player_settings::video_patch(session.current));
    session.edit();
    const int original = session.current.fps;
    session.draft.fps = 120;
    int live = original, calls = 0;
    bool reject_restore = false;
    auto setter = [&](const host_settings::Video &v, std::string &error) {
        ++calls;
        if (reject_restore && v.fps == original) { error = "display unavailable"; return false; }
        live = v.fps; return true;
    };
    assert(session.apply(100, setter));
    auto external = at1_player_settings::read_player(session.path);
    external["fps_limit"] = "144";
    at1_player_settings::atomic_ini(session.path, external);
    reject_restore = true;
    assert(!session.apply(101, setter)); // Keep hits concurrent-edit conflict.
    assert(session.preview && session.current.fps == original && live == 120);
    assert(session.note.find("REVERT FAILED: display unavailable") == 0);
    assert(session.note.find("Not saved:") != std::string::npos);
    assert(at1_player_settings::read_player(session.path) == external);
    reject_restore = false;
    assert(session.cancel(setter) && !session.preview && live == original);
    assert(session.draft.fps == original && calls == 3);
    // Successful rollback after another save conflict keeps the normal message.
    session.edit(); session.draft.fps = 120;
    assert(session.apply(200, setter));
    external["fps_limit"] = "165";
    at1_player_settings::atomic_ini(session.path, external);
    assert(!session.apply(201, setter));
    assert(!session.preview && live == original);
    assert(session.note.find("Not saved:") == 0);
    assert(session.note.find("REVERT FAILED") == std::string::npos);
    assert(at1_player_settings::read_player(session.path) == external);
}
''')
    exe = tmp_path / 'recovery'
    subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=undefined', '-fno-sanitize-recover=all',
                    '-I' + str(ROOT / 'upstream/runtime/host'), str(source), '-o', str(exe)], check=True)
    subprocess.run([str(exe), str(tmp_path / 'player.ini')], check=True)
