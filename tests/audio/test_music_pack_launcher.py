"""Production plan/environment fragments; OS filesystem boundary stubbed, no game."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import subprocess
import tempfile
import unittest
from native_player_environment_fixture import environment_harness
ROOT=Path(__file__).resolve().parents[2]
class MusicPackLauncher(unittest.TestCase):
    def test_plan_environment_and_ini(self):
        source=(ROOT/'native/port_launcher.cpp').read_text()
        plan=source[source.index('    // A configured pack overrides defaults.'):source.index('    if (!p.textures.empty()) p.environment[L"PS2_NATIVE_TEXTURES"]')]
        environment=environment_harness(source)
        lower=source[source.index('W lower('):source.index('W absolute(')]
        self.assertIn('{L"--music-pack", L"music_pack"}',source)
        self.assertIn('--music-pack FILE',source)
        harness=r'''
#include "at1_player_settings.hpp"
#include <cassert>
#include <cwchar>
#include <iostream>
using W=std::wstring;using Settings=std::map<W,W>;
void require(bool b,const std::string&s){if(!b)throw std::runtime_error(s);}
std::string utf8(const W&s){return std::string(s.begin(),s.end());}
struct Plan{W data=L"C:\\game\\user-data";Settings environment;};
struct Diagnostics{bool check_music_pack=false,music_pack_override=false;};
W installed_music_pack(const W&,const W&,bool check){return check?L"C:\\game\\music-pack\\manifest.txt":L"";}
// Explicit Win32 boundaries: path normalization/reparse detection are already
// implemented by the launcher; this fixture exercises their plan consumers.
namespace fs {struct path{W value;path(const W&v):value(v){}path parent_path()const{return path(value.substr(0,value.rfind(L'\\')));}W wstring()const{return value;}};}
W join(const W&root,const W&leaf){return leaf.find(L':')!=W::npos?leaf:root+L"\\"+leaf;}
bool file(const W&p){return p.find(L"missing")==W::npos&&p.ends_with(L".txt");}
void no_reparse(const W&p){require(p.find(L"junction")==W::npos,"reparse");}
bool within(const W&child,const W&parent){return child==parent||child.rfind(parent+L"\\",0)==0;}
std::vector<wchar_t> inherited;bool freed=false;
wchar_t* GetEnvironmentStringsW(){return inherited.data();}
void FreeEnvironmentStringsW(wchar_t*p){assert(p==inherited.data());freed=true;}
'''+lower+environment+r'''
Plan run(Settings settings,const Diagnostics& diagnostics={}){Plan p;const W root=L"C:\\game";
'''+plan+r'''
return p;}
Settings child(const Plan&p){inherited.clear();freed=false;
for(auto item:{L"AT1_LOSSLESS_MUSIC=D:\\old\\manifest.txt",L"PS2_UNREQUESTED=1",L"DOD_TEST=bad",L"SteamAppId=123"}){
 inherited.insert(inherited.end(),item,item+wcslen(item));inherited.push_back(0);
}inherited.push_back(0);const auto block=environment(p);assert(freed);Settings result;
for(auto at=block.data();*at;at+=wcslen(at)+1){W item(at);auto eq=item.find(L'=');result[item.substr(0,eq)]=item.substr(eq+1);}return result;}
int main(){
 assert(at1_player_settings::parse("[launcher]\nmusic_pack=music/manifest.txt\n").at("music_pack")=="music/manifest.txt");
 assert(at1_player_settings::player_keys.count("music_pack"));
 auto inheritedOnly=child(run({}));assert(!inheritedOnly.count(L"at1_lossless_music"));
 assert(inheritedOnly.at(L"steamappid")==L"123"&&!inheritedOnly.count(L"ps2_unrequested"));
 auto relative=child(run({{L"music_pack",L"music\\manifest.txt"}}));
 assert(relative.at(L"at1_lossless_music")==L"C:\\game\\music\\manifest.txt");
 auto absolute=child(run({{L"music_pack",L"D:\\music pack\\manifest.txt"}}));
 assert(absolute.at(L"at1_lossless_music")==L"D:\\music pack\\manifest.txt");
 assert(!child(run({{L"music_pack",L""}})).count(L"at1_lossless_music"));
 const auto original=child(run({}, {true,false}));
 assert(original.at(L"ps2_player_soundtrack")==L"original"&&!original.count(L"at1_lossless_music"));
 const auto installed=child(run({{L"soundtrack",L"installed"}}, {true,false}));
 assert(installed.at(L"ps2_player_soundtrack")==L"installed"&&installed.at(L"at1_lossless_music").ends_with(L"music-pack\\manifest.txt"));
 assert(!child(run({{L"soundtrack",L"installed"}}, {true,true})).count(L"ps2_player_soundtrack"));
 for(auto value:{L"music\\missing.txt",L"music\\folder",L"junction\\manifest.txt",L"user-data\\manifest.txt",L"manifest.txt"}){
  bool rejected=false;try{run({{L"music_pack",value}});}catch(...){rejected=true;}assert(rejected);
 }
 std::cout<<"music pack CLI/INI mapping, read-only path gates, sanitized/override/disable environment PASS\n";
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'test.cpp';path.write_text(harness)
            exe=Path(tmp)/'test'
            subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all',
                '-I'+str(ROOT/'native'),str(path),'-o',str(exe)],check=True)
            subprocess.run([str(exe)],check=True)
if __name__=='__main__': unittest.main()

