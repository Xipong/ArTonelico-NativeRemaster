"""Old native/PCSX2 settings can upgrade without selecting a retired renderer."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def test_retired_video_settings_and_real_menu_transaction(tmp_path):
    executable = tmp_path / 'settings-upgrade'
    subprocess.run([
        'g++', '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(ROOT / 'upstream/runtime/host'), '-I' + str(ROOT/'native'),
        str(ROOT / 'tests/ui/native_settings_upgrade_cpu.cpp'), '-o', str(executable),
    ], check=True, timeout=60)
    subprocess.run([str(executable), str(tmp_path)], check=True, timeout=10)


def test_production_launcher_upgrade_and_layer_precedence(tmp_path):
    launcher = (ROOT / 'native/port_launcher.cpp').read_text()
    start = launcher.index('Settings launcher_settings(')
    read_settings = launcher[start:launcher.index('uint64_t decimal(', start)]
    start = launcher.index('    Settings merge(Settings defaults, const Settings &cli) const')
    merge = launcher[start:launcher.index('\n\n};', start)]
    # Execute production read/filter/merge functions. Only Windows string/output
    # primitives are substituted; the whole native executable is covered by the
    # Windows launcher suite, not claimed by this portable function-level test.
    code = r'''
#include "at1_player_settings.hpp"
#include <cassert>
#include <fstream>
#include <iostream>
namespace port {
using W=std::wstring;using Settings=std::map<W,W>;namespace fs=std::filesystem;
constexpr int STD_ERROR_HANDLE=2;
std::string diagnostics;
int GetStdHandle(int handle){assert(handle==STD_ERROR_HANDLE);return handle;}
void output(const std::string &text,int handle){assert(handle==STD_ERROR_HANDLE);diagnostics+=text;}
W wide(const std::string &text){return {text.begin(),text.end()};}
void require(bool ok,const std::string &why){at1_player_settings::require(ok,why);}
/*READ_SETTINGS*/
struct Store {W selected=L"isolated-data";Settings saved;
/*MERGE*/
};
}
std::string read_bytes(const std::filesystem::path &p){std::ifstream in(p,std::ios::binary);return {std::istreambuf_iterator<char>(in),{}};}
void write(const std::filesystem::path &p,const std::string &s){std::ofstream out(p,std::ios::binary);out<<s;assert(out.good());}
int main(int argc,char **argv){
    assert(argc==2);namespace prefs=at1_player_settings;
    const std::filesystem::path path=std::filesystem::path(argv[1])/"defaults.ini";
    const std::string defaults_text="[launcher]\nrenderer=pcsx2\nscale=2\nrender_percent=150\n"
        "profile=custom\nwidth=1600\nheight=1000\nfps_limit=60\n";
    write(path,defaults_text);port::Settings defaults;port::read_ini(defaults,path.wstring(),true);
    assert(!defaults.contains(L"renderer")&&!defaults.contains(L"scale"));
    assert(defaults.at(L"render_percent")==L"150"&&read_bytes(path)==defaults_text);
    assert(port::diagnostics.find("Ignoring retired INI renderer=pcsx2")!=std::string::npos);
    assert(port::diagnostics.find("Ignoring retired INI scale=2")!=std::string::npos);
    const auto saved_path=path.parent_path()/"player-settings.ini";
    const std::string saved_text="[launcher]\nrenderer=native\nscale=6\nrender_percent=75\n"
        "profile=desktop-fhd\nfps_limit=144\n";
    write(saved_path,saved_text);port::Store store;
    store.saved=port::launcher_settings(prefs::read_player(saved_path));
    auto merged=store.merge(defaults,{});
    assert(!merged.contains(L"renderer")&&!merged.contains(L"scale"));
    assert(!merged.contains(L"width")&&!merged.contains(L"height"));
    assert(merged.at(L"render_percent")==L"75"&&merged.at(L"fps_limit")==L"144");
    merged=store.merge(defaults,{{L"render_percent",L"200"},{L"fps_limit",L"30"}});
    assert(merged.at(L"render_percent")==L"200"&&merged.at(L"fps_limit")==L"30");
    assert(read_bytes(saved_path)==saved_text&&read_bytes(path)==defaults_text);
    store.saved=port::launcher_settings(prefs::parse("[launcher]\nrenderer=native\nscale=6\n"));
    merged=store.merge(port::launcher_settings(prefs::parse("[launcher]\nscale=2\n")),{});
    assert(!merged.contains(L"render_percent"));

    // A location record must retain extra keys for its one-key validation.
    const std::string location="[launcher]\nuser_data=isolated\nrenderer=pcsx2\n";
    write(path,location);const auto before=port::diagnostics;port::Settings raw_location;
    port::read_ini(raw_location,path.wstring(),true,false);
    assert(raw_location.contains(L"renderer")&&raw_location.size()==2);
    assert(port::diagnostics==before&&read_bytes(path)==location);
    std::cout<<"PASS production launcher: old video filtering, diagnostics and defaults/player/CLI precedence\n";
}
'''.replace('/*READ_SETTINGS*/', read_settings).replace('/*MERGE*/', merge)
    source = tmp_path / 'launcher-upgrade.cpp'
    source.write_text(code)
    executable = tmp_path / 'launcher-upgrade'
    subprocess.run([
        'g++', '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(ROOT / 'native'), str(source), '-o', str(executable),
    ], check=True, timeout=60)
    subprocess.run([str(executable), str(tmp_path)], check=True, timeout=10)
