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
    prefix = source[start:end].replace('bool draw_packet(Cpu &c, const Binding &b)', 'bool admitted()').replace('prepare_catalog(b);', 'prepare_catalog();')
    code = '''#include <cstdlib>
#include <string>
constexpr bool scratch_packet_contract_verified=true;
void prepare_catalog(){}
namespace ee::live { bool has_loaded_libraries(){return std::getenv("TEST_LIVE")!=nullptr;} }
namespace os { std::string env(const char*key){auto*p=std::getenv(key);return p?p:"";} }
''' + prefix + '\nreturn true;}\nint main(){return admitted()?1:0;}\n'
    with tempfile.TemporaryDirectory() as tmp:
        p = Path(tmp)
        (p / 'test.cpp').write_text(code)
        subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror', str(p/'test.cpp'), '-o', str(p/'test')], check=True)
        for names in (None, '', '0', 'true', '1'):
            for commands in (None, '', '0', 'true', '1'):
                for menu in (None, '', '0', 'true', '1'):
                    for live in (False, True):
                        env = dict(os.environ)
                        for key in ('PS2_AT1_NATIVE_BATTLE_NAMES', 'PS2_AT1_NATIVE_BATTLE_COMMANDS', 'PS2_AT1_NATIVE_MENU_TITLES', 'TEST_LIVE'):
                            env.pop(key, None)
                        if names is not None: env['PS2_AT1_NATIVE_BATTLE_NAMES'] = names
                        if commands is not None: env['PS2_AT1_NATIVE_BATTLE_COMMANDS'] = commands
                        if menu is not None: env['PS2_AT1_NATIVE_MENU_TITLES'] = menu
                        if live: env['TEST_LIVE'] = '1'
                        result = subprocess.run([str(p/'test')], env=env, timeout=10)
                        assert result.returncode == int(not live and (names == '1' or commands == '1' or menu == '1'))
