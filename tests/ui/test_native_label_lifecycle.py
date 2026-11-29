"""Execute the production pre-mutation guards, not a duplicate policy predicate.

Other native subsystems are inert fixtures. This establishes admission before
serialization/ELF writes/reset; it is not a whole-machine savestate roundtrip.
"""
from pathlib import Path
import os
import re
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
        admission = prefix('enum class TimelineOperation', 'const char *state_header_error')
        state_prefix = re.search(r'^void machine_state_prefix\(.*?^\}', source, re.M | re.S)[0]
        state = prefix('void machine_state(state::Stream &s) {', '    s.pod(g_cpu);') + '    ++mutations;\n}\n'
        elf = re.search(r'^bool load_elf\(std::span.*?^\}', source, re.M | re.S)[0]
        boot = prefix('void boot(std::uint32_t entry, const std::vector<std::string> &args) {',
                      '    boot_started = true;') + '    (void)entry; (void)args; boot_started = true; ++mutations;\n}\n'
        fixture = r'''
#include <cstdint>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
namespace ps2 {
int mutations = 0;
unsigned resets = 0;
unsigned writes = 0;
constexpr unsigned kRamSize=32u<<20, kScratchpadBase=0x70000000u, kScratchpadSize=16384;
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
std::uint32_t physical(std::uint32_t a){return a&0x1fffffffu;}
void copy_to_ram(unsigned at,const void *data,std::size_t n){++writes;std::memcpy(g_ram+at,data,n);}
void fill_ram(unsigned at,int value,std::size_t n){++writes;std::memset(g_ram+at,value,n);}
void watch_span(unsigned,unsigned,const char*){}
namespace scratch_revision { void invalidate(){++resets;} void written(unsigned,unsigned){++writes;} }
namespace at1_scene_capture { void retire_for_guest_reset(bool = true){++resets;} }
namespace at1::native_packets { void reset(){++resets;} }
void reset_native_input(){++resets;}
void invalidate_window_instances() {}
void retire_native_timeline(bool) {++mutations;}
namespace gs { unsigned reset_source_timeline(unsigned) { return 0; } }
struct { std::string disc_path; } g_options;
namespace disc {
bool mounted = false;
bool is_open() { return mounted; }
}
bool loaded = false;
bool fastboot_guard=false,text_guard=false,wide_guard=false;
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
enum class Phase { disabled,playing };
struct Session {
    void cancel() {++resets;fastboot_guard=false;}
    bool state_requires_cold_boot() { return fastboot_guard; }
    Phase phase() { return fastboot_guard?Phase::playing:Phase::disabled; }
};
Session &session() { static Session s; return s; }
}
namespace at1_text { bool state_requires_cold_boot() { return text_guard; } }
namespace at1_widescreen {
struct Session { bool enabled() { return wide_guard; } }; Session &session() { static Session s; return s; }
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
struct Session { void state(state::Stream &,bool) {} }; Session &session() { static Session s; return s; }
}
'''
        fixture += declarations + admission + state_prefix + state + elf + boot + '\n}\n'
        fixture += r'''
int main() {
    using namespace ps2;
    unsigned checks = 0;
    auto check = [&](bool ok) { ++checks; if (!ok) throw std::runtime_error("lifecycle guard mismatch"); };
    const auto put=[](auto &data,unsigned at,auto value){std::memcpy(data.data()+at,&value,sizeof value);};
    const auto image=[&] {
        std::vector<std::uint8_t> data(128);std::memcpy(data.data(),"\x7f" "ELF",4);
        put(data,24,0x3000u);put(data,28,52u);put(data,42,std::uint16_t(24));put(data,44,std::uint16_t(1));
        put(data,52,1u);put(data,56,100u);put(data,60,0x1000u);put(data,68,4u);put(data,72,8u);
        data[100]=1;data[101]=2;data[102]=3;data[103]=4;return data;
    };
    const auto clear=[] {mutations=0;resets=writes=0;std::fill_n(g_ram+0x1000,16,0xa5);std::fill_n(g_spr,16,0xa5);};
    for (bool has_catalog : {false, true}) for (bool opted : {false, true}) for (bool started : {false, true}) {
        loaded = has_catalog; opt_in = opted ? "C:/private/menu.at1labels" : "";
        for (bool reading : {false, true}) {
            boot_started = started; mutations = 0; resets = 0; bool refused = false;
            state::Stream s{reading};
            try { machine_state(s); } catch (const std::runtime_error &) { refused = true; }
            check(refused == (has_catalog || opted));
            check(mutations == (refused ? 0 : 1));
            check(refused ? resets==0 : resets>0);
        }
        boot_started = started; clear();
        std::uint32_t entry = 0x1234;
        bool allowed = load_elf(image(), entry);
        check(allowed == !(has_catalog || (started && opted)));
        check(mutations == (allowed ? 1 : 0));
        check(entry == (allowed?0x3000u:0x1234u));
        check(allowed?writes==2:!resets&&!writes);
        for (bool configured : {false, true}) for (bool mounted : {false, true}) {
            g_options.disc_path = configured ? "disc.at1layout" : "";
            disc::mounted = mounted;
            boot_started = started; mutations = 0; resets = 0; bool refused = false;
            try { boot(entry, {}); } catch (const std::runtime_error &) { refused = true; }
            check(refused == ((configured && !mounted) || (started && (has_catalog || opted))));
            check(mutations == (refused ? 0 : 2));
            check(refused ? resets==0 : resets>0);
            check(boot_started == (refused ? started : true));
        }
    }
    loaded=false;opt_in.clear();boot_started=true;g_options.disc_path.clear();
    for(unsigned policy=1;policy<=3;++policy) {
        fastboot_guard=policy==1;text_guard=policy==2;wide_guard=policy==3;
        clear();state::Stream s{true};bool refused=false;
        try{machine_state(s);}catch(const std::runtime_error&){refused=true;}
        check(refused&&!mutations&&!resets);
        std::uint32_t entry=0x1234;check(!load_elf(image(),entry));
        check(entry==0x1234&&!mutations&&!resets&&!writes);
        refused=false;try{boot(entry,{});}catch(const std::runtime_error&){refused=true;}
        check(refused&&!mutations&&!resets&&fastboot_guard==(policy==1));
    }
    fastboot_guard=text_guard=wide_guard=false;
    // A damaged later segment must not install an earlier valid segment or
    // discard the native owners/input actions of the currently running image.
    for(unsigned damage=0;damage<7;++damage) {
        auto data=image();put(data,44,std::uint16_t(2));
        put(data,76,1u);put(data,80,100u);put(data,84,0x2000u);put(data,92,4u);put(data,96,8u);
        if(damage==0)data.resize(11);
        if(damage==1)data[0]=0;
        if(damage==2)put(data,44,std::uint16_t(4));
        if(damage==3)put(data,80,0xfffffff0u);
        if(damage==4)put(data,84,kRamSize-2);
        if(damage==5)put(data,84,kScratchpadBase+kScratchpadSize-2);
        if(damage==6)put(data,96,0xffffffffu);
        clear();std::uint32_t entry=0x1234;check(!load_elf(data,entry));
        check(entry==0x1234&&!mutations&&!resets&&!writes);
        check(std::all_of(g_ram+0x1000,g_ram+0x1010,[](auto v){return v==0xa5;}));
        check(std::all_of(g_spr,g_spr+16,[](auto v){return v==0xa5;}));
    }
    // Preserve zero-all-then-copy order, scratchpad admission and the existing
    // ignored-empty-segment rule after the complete image has been admitted.
    auto data=image();put(data,44,std::uint16_t(2));
    put(data,76,1u);put(data,80,100u);put(data,84,0x1000u);put(data,92,0u);put(data,96,8u);
    clear();std::uint32_t entry=0;check(load_elf(data,entry));
    check(std::equal(g_ram+0x1000,g_ram+0x1008,std::array<std::uint8_t,8>{1,2,3,4,0,0,0,0}.begin()));
    put(data,84,kScratchpadBase+8);put(data,92,4u);clear();check(load_elf(data,entry));
    check(std::equal(g_spr+8,g_spr+16,std::array<std::uint8_t,8>{1,2,3,4,0,0,0,0}.begin()));
    put(data,84,0x03000000u);put(data,92,0u);clear();check(load_elf(data,entry));
    check(g_ram[0x1000]==1&&entry==0x3000&&mutations==1);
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
