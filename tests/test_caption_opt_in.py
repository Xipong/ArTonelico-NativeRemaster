"""Execute the production draw_packet admission prefix; no game assets required."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def test_caption_opt_in():
    header = (ROOT / 'native/at1_texture_labels.hpp').read_text()
    assert 'scratch_packet_contract_verified = true' in header
    assert 'draw_contract_verified = false' in header
    assert 'packet_contract_verified = false' in header
    assert header == (ROOT / 'upstream/runtime/runtime/include/at1_texture_labels.hpp').read_text()
    source = (ROOT / 'native/at1_texture_labels.cpp').read_text()
    start = source.index('bool draw_packet(Cpu &c, const Binding &b) {')
    end = source.index('    // Downstream', start)
    prefix = source[start:end].replace('bool draw_packet(Cpu &c, const Binding &b)', 'bool admitted(const Binding &b)')
    catalog_gate = source[source.index('bool same(const Binding &b)'):source.index('bool resident(const Binding &b)')]
    code = '''#include <cstdlib>
#include <string>
constexpr bool scratch_packet_contract_verified=true;
struct Binding { bool shared_title_layout; std::string profile_sha256; };
struct { bool ready, shared_titles; std::string profile; } state;
void prepare_catalog(const Binding &){}
namespace ee::live { bool has_loaded_libraries(){return std::getenv("TEST_LIVE")!=nullptr;} }
namespace os { std::string env(const char*key){auto*p=std::getenv(key);return p?p:"";} }
''' + catalog_gate + prefix + '''
return true;}
int main(){
    const auto mode=os::env("TEST_CATALOG");
    state={mode!="unready",mode!="disabled",mode=="wrong-profile" ? "other" : "bound"};
    return admitted({!mode.empty() && mode!="no-layout", "bound"})?1:0;
}
'''
    with tempfile.TemporaryDirectory() as tmp:
        p = Path(tmp)
        (p / 'test.cpp').write_text(code)
        subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror', str(p/'test.cpp'), '-o', str(p/'test')], check=True)
        flags = ['PS2_AT1_NATIVE_BATTLE_'+suffix for suffix in ('NAMES', 'COMMANDS', 'HEADINGS', 'STATS')]
        menu = 'PS2_AT1_NATIVE_MENU_TITLES'
        base = {k:v for k,v in os.environ.items() if k not in (*flags, menu, 'TEST_LIVE', 'TEST_CATALOG')}
        def expect(overrides, *, enabled):
            for live in (False, True):
                env = {**base, **overrides, **({'TEST_LIVE':'1'} if live else {})}
                result = subprocess.run([str(p/'test')], env=env, timeout=10)
                assert result.returncode == int(enabled and not live), (overrides, live)
        expect({}, enabled=False)
        for flag in flags:
            for value in ('', '0', 'true', '1'):
                expect({flag:value}, enabled=value=='1')
        expect(dict.fromkeys(flags, '1'), enabled=True)
        # A raw menu option alone is not an authenticated, matching catalog.
        expect({menu:'1'}, enabled=False)
        for mode in ('valid', 'unready', 'disabled', 'wrong-profile', 'no-layout'):
            expect({'TEST_CATALOG':mode}, enabled=mode=='valid')
