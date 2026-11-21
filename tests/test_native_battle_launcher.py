"""Portable fixtures for exact launcher plan/environment functions.

Win32 environment acquisition/free are stubbed; this is NOT a Windows child
process test. Embedded startup tests exercise the actual Win32 entrypoint.
"""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest
from native_player_environment_fixture import environment_harness

ROOT = Path(__file__).resolve().parents[1]

class BattleLauncher(unittest.TestCase):
    def test_plan_environment_and_ini_schema(self):
        source = (ROOT/'native/port_launcher.cpp').read_text(encoding='utf-8')
        plan = source[source.index('    // Explicit group values override the installed text table'):source.index('    bool text_enabled')]
        decimal = source[source.index('uint64_t decimal('):source.index('using MusicPackCheck')]
        environment = environment_harness(source)
        lower = source[source.index('W lower('):source.index('W absolute(')]
        harness = r'''
#include "at1_player_settings.hpp"
#include <cassert>
#include <cwchar>
#include <iostream>
// Rename only this source-function fixture boundary, after all platform headers.
// Do not redeclare or override imported WinAPI symbols on Windows.
#define GetEnvironmentStringsW fixture_GetEnvironmentStringsW
#define FreeEnvironmentStringsW fixture_FreeEnvironmentStringsW
using W=std::wstring;using Settings=std::map<W,W>;
void require(bool b,const std::string&s){if(!b)throw std::runtime_error(s);}
std::string utf8(const W&s){return std::string(s.begin(),s.end());}
struct Plan{W language=L"ru-opening";Settings environment;};
std::vector<wchar_t> inherited;bool freed=false;
wchar_t *GetEnvironmentStringsW(){return inherited.data();}
void FreeEnvironmentStringsW(wchar_t *p){assert(p==inherited.data());freed=true;}
''' + lower + decimal + environment + r'''
Plan run(Settings settings,bool catalog=true,W language=L"ru-opening",bool battle_text_active=false,bool sources=false){
 Plan p;p.language=language;if(catalog)p.environment[L"PS2_AT1_NATIVE_LABELS"]=L"catalog";
''' + plan + r'''
return p;}
Settings child(const Plan&p){
 inherited.clear();freed=false;
 for(auto item:{L"PS2_AT1_NATIVE_BATTLE_NAMES=1",L"ps2_at1_native_battle_commands=1",L"PS2_UNREQUESTED=1",L"DOD_TEST=bad",L"WSLENV=bad",L"SteamAppId=123",L"SDL_GAMECONTROLLERCONFIG=preserve"}){
   inherited.insert(inherited.end(),item,item+wcslen(item));inherited.push_back(0);
 }
 inherited.push_back(0);const auto block=environment(p);assert(freed);Settings result;
 for(auto at=block.data();*at;at+=wcslen(at)+1){W item(at);const auto eq=item.find(L'=');assert(eq!=W::npos);result[item.substr(0,eq)]=item.substr(eq+1);}
 assert(result[L"steamappid"]==L"123"&&result[L"sdl_gamecontrollerconfig"]==L"preserve");
 assert(!result.count(L"ps2_unrequested")&&!result.count(L"dod_test")&&!result.count(L"wslenv"));
 return result;
}
int main(){
 assert(run({}).environment.size()==1);
 for(auto settings:{Settings{},Settings{{L"native_battle_names",L"0"},{L"native_battle_commands",L"0"}}}){
   const auto c=child(run(settings));assert(!c.count(L"ps2_at1_native_battle_names")&&!c.count(L"ps2_at1_native_battle_commands"));
 }
 const auto enabled=child(run({{L"native_battle_names",L"1"},{L"native_battle_commands",L"1"}}));
 assert(enabled.at(L"ps2_at1_native_battle_names")==L"1"&&enabled.at(L"ps2_at1_native_battle_commands")==L"1");
 for(auto key:{L"native_battle_names",L"native_battle_commands"}){
   const auto c=child(run({{key,L"1"}}));assert(c.count(L"ps2_at1_native_battle_names")+c.count(L"ps2_at1_native_battle_commands")==1);
   for(auto value:{L"",L"-1",L"2",L"yes"}){bool bad=false;try{run({{key,value}});}catch(...){bad=true;}assert(bad);}
   for(int mode=0;mode<2;++mode){bool bad=false;try{run({{key,L"1"}},mode!=0,mode==1?L"japanese":L"ru-opening");}catch(...){bad=true;}assert(bad);}
   const auto packed=child(run({{key,L"1"}},true,L"japanese",false,true));
   assert(packed.count(key==W(L"native_battle_names")?L"ps2_at1_native_battle_names":L"ps2_at1_native_battle_commands"));
   bool missing=false;try{run({{key,L"1"}},false,L"japanese",false,true);}catch(...){missing=true;}assert(missing);
   assert(at1_player_settings::ini_keys.count(utf8(key)));assert(!at1_player_settings::player_keys.count(utf8(key)));
 }
 assert(run({{L"native_battle_names",L"0"}},false,L"japanese").environment.empty());
 assert(run({},true,L"ru-opening",true).environment.size()==3);
 assert(run({{L"native_battle_names",L"0"}},true,L"ru-opening",true).environment.size()==2);
 std::cout<<"PASS production plan/environment source functions; Win32 boundary stubbed\n";
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'launcher.cpp'; path.write_text(harness,encoding='utf-8')
            exe=Path(tmp)/'launcher'
            command=shlex.split(os.environ.get('CXX','c++'))+['-std=c++20','-Wall','-Wextra','-Werror','-I'+str(ROOT/'native'),str(path),'-o',str(exe)]
            if os.environ.get('AT1_SANITIZE')=='1': command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all']
            subprocess.run(command,check=True,timeout=120)
            subprocess.run([str(exe)],check=True,timeout=60)

if __name__=='__main__': unittest.main()
