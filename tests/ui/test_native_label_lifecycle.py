"""Execute the production pre-mutation guards, not a duplicate policy predicate.

Other native subsystems are inert fixtures. This establishes admission before
serialization/ELF writes/reset; it is not a whole-machine savestate roundtrip.
"""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class NativeLabelLifecycle(unittest.TestCase):
    def test_production_pre_mutation_guards(self):
        cxx = shutil.which('g++')
        if not cxx:
            self.skipTest('g++ unavailable')
        source = (ROOT / 'upstream/runtime/runtime/src/system.cpp').read_text(encoding='utf-8')

        def prefix(begin, end):
            start = source.index(begin)
            return source[start:source.index(end, start)]

        declarations = prefix('bool boot_started = false;', 'struct Event {')
        state = prefix('void machine_state(state::Stream &s) {', '    s.pod(g_cpu);') + '    ++mutations;\n}\n'
        elf = prefix('bool load_elf(std::span<const std::uint8_t> data, std::uint32_t &entry) {',
                     '    if (data.size() < 52') + '    (void)data; (void)entry; ++mutations; return true;\n}\n'
        boot = prefix('void boot(std::uint32_t entry, const std::vector<std::string> &args) {',
                      '    boot_started = true;') + '    (void)entry; (void)args; boot_started = true; ++mutations;\n}\n'
        fixture = r'''
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
namespace ps2 {
int mutations = 0;
unsigned resets = 0;
namespace scratch_revision { void invalidate(){++resets;} }
namespace at1_scene_capture { void retire_for_guest_reset(bool = true){++resets;} }
namespace at1::native_packets { void reset(){++resets;} }
void reset_native_input(){++resets;}
void invalidate_window_instances() {}
namespace gs { unsigned reset_source_timeline(unsigned) { return 0; } }
struct { std::string disc_path; } g_options;
namespace disc {
bool mounted = false;
bool is_open() { return mounted; }
}
bool loaded = false;
std::string opt_in;
namespace os { std::string env(const char *name) {
    if (std::string(name) != "PS2_AT1_NATIVE_LABELS") throw std::runtime_error("wrong environment owner");
    return opt_in;
} }
namespace at1_texture_labels { bool state_requires_cold_boot() { return loaded; } }
namespace at1_desktop_pointer {
struct Session { void cancel() {} void reset_timeline(unsigned) {} }; Session &session() { static Session s; return s; }
}
namespace at1_fastboot {
enum class Phase { disabled };
struct Session {
    void cancel() {} bool state_requires_cold_boot() { return false; }
    Phase phase() { return Phase::disabled; }
};
Session &session() { static Session s; return s; }
}
namespace at1_text { bool state_requires_cold_boot() { return false; } }
namespace at1_widescreen {
struct Session { bool enabled() { return false; } }; Session &session() { static Session s; return s; }
}

constexpr char kStateMagic[8]{};
constexpr std::uint32_t kStateVersion=16;
const char *state_header_error(const char *, std::uint32_t) { return nullptr; }
namespace state { struct Stream {
    bool read;
    bool loading() const { return read; }
    void bytes(char *, std::size_t) {}
    void pod(std::uint32_t &) {}
    void tag(const char *) {}
}; }
namespace at1_native_resources {
struct Session { void state(state::Stream &) {} }; Session &session() { static Session s; return s; }
}
'''
        fixture += declarations + state + elf + boot + '\n}\n'
        fixture += r'''
int main() {
    using namespace ps2;
    unsigned checks = 0;
    auto check = [&](bool ok) { ++checks; if (!ok) throw std::runtime_error("lifecycle guard mismatch"); };
    for (bool has_catalog : {false, true}) for (bool opted : {false, true}) for (bool started : {false, true}) {
        loaded = has_catalog; opt_in = opted ? "C:/private/menu.at1labels" : "";
        for (bool reading : {false, true}) {
            boot_started = started; mutations = 0; resets = 0; bool refused = false;
            state::Stream s{reading};
            try { machine_state(s); } catch (const std::runtime_error &) { refused = true; }
            check(refused == (has_catalog || opted));
            check(mutations == (refused ? 0 : 1));
            check(resets == (refused ? 0u : (reading ? 4u : 3u)));
        }
        boot_started = started; mutations = 0;
        std::uint32_t entry = 0x1234;
        bool allowed = load_elf({}, entry);
        check(allowed == !(has_catalog || (started && opted)));
        check(mutations == (allowed ? 1 : 0));
        check(entry == 0x1234);
        for (bool configured : {false, true}) for (bool mounted : {false, true}) {
            g_options.disc_path = configured ? "disc.at1layout" : "";
            disc::mounted = mounted;
            boot_started = started; mutations = 0; resets = 0; bool refused = false;
            try { boot(entry, {}); } catch (const std::runtime_error &) { refused = true; }
            check(refused == ((configured && !mounted) || (started && (has_catalog || opted))));
            check(mutations == (refused ? 0 : 1));
            check(resets == (refused ? 0u : 1u));
            check(boot_started == (refused ? started : true));
        }
    }
    std::printf("%u pre-mutation lifecycle checks passed\n", checks);
}
'''
        with tempfile.TemporaryDirectory(prefix='label-lifecycle-', dir=os.environ.get('AGENT_OBJ_DIR')) as tmp:
            folder = Path(tmp)
            src = folder / 'guard.cpp'
            exe = folder / 'guard'
            src.write_text(fixture, encoding='utf-8')
            result = subprocess.run([cxx, '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
                                     str(src), '-o', str(exe)], capture_output=True, text=True, timeout=60)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('pre-mutation lifecycle checks passed', result.stdout)
            print(result.stdout.strip())


if __name__ == '__main__':
    unittest.main()
