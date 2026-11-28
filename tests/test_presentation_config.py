from pathlib import Path
import subprocess
ROOT=Path(__file__).resolve().parents[1]
def test_real_presentation_config(tmp_path):
    launcher=(ROOT/'native/port_launcher.cpp').read_text()
    assert '{L"--present-mode", L"present_mode"}' in launcher
    assert '{L"--frame-latency", L"frame_latency"}' in launcher
    assert 'at1_player_settings::presentation_environment(settings)' in launcher
    assert 'p.environment.insert(presentation.begin(),presentation.end());' in launcher
    envsource=launcher[launcher.index('bool replaced_environment('):launcher.index('void mkdir_owned(')]
    install_start=launcher.index('    const auto inherited = current_environment();')
    install=launcher[install_start:launcher.index('    require(SetCurrentDirectoryW(',install_start)]
    code=r'''
#include "at1_player_settings.hpp"
#include <cassert>
#include <cwchar>
namespace embedded_env {
using W=std::wstring;using Settings=std::map<W,W>;
struct Plan{Settings environment;};
void require(bool b,const std::string&s){if(!b)throw std::runtime_error(s);}
W lower(W s){for(auto&c:s)if(c>=L'A'&&c<=L'Z')c+=32;return s;}
wchar_t inherited[]=L"PS2_PRESENT_MODE=mailbox\0PS2_FRAME_LATENCY=8\0SteamAppId=123\0";
wchar_t* GetEnvironmentStringsW(){return inherited;}
void FreeEnvironmentStringsW(wchar_t*){}
/*ENVIRONMENT*/
Settings actual;
std::string utf8(const W&s){return {s.begin(),s.end()};} // test environment keys are ASCII
int _wputenv_s(const wchar_t*key,const wchar_t*value){if(*value)actual[lower(key)]=value;else actual.erase(lower(key));return 0;}
Settings read(const Plan&p){actual=current_environment();
/*INSTALL*/
return actual;}
}
using namespace at1_player_settings;
int main(int argc,char**argv){
 assert(argc==2);
 const auto automatic=embedded_env::read({});assert(!automatic.count(L"ps2_present_mode")&&!automatic.count(L"ps2_frame_latency")&&automatic.at(L"steamappid")==L"123");
 const auto explicitMode=embedded_env::read({presentation_environment(std::map<std::wstring,std::wstring>{{L"present_mode",L"fifo"},{L"frame_latency",L"1"}})});
 assert(explicitMode.at(L"ps2_present_mode")==L"fifo"&&explicitMode.at(L"ps2_frame_latency")==L"1");
 for(auto mode:{"auto","fifo","mailbox","immediate","relaxed"})for(int n=0;n<=8;++n){
  Settings s{{"present_mode",mode},{"frame_latency",std::to_string(n)},{"no_limit","0"}};
  auto env=presentation_environment(s);
  assert(env.count("PS2_PRESENT_MODE")==unsigned(std::string(mode)!="auto"));
  assert(env.count("PS2_FRAME_LATENCY")==unsigned(n!=0));
  if(n)assert(env.at("PS2_FRAME_LATENCY")==std::to_string(n));
  if(std::string(mode)!="auto")assert(env.at("PS2_PRESENT_MODE")==mode);
  assert(!env.count("PS2_NO_LIMIT")&&!env.count("PS2_PRESENT_FPS"));
  assert(parse(serialize(s))==s);
 }
 assert(presentation_environment(Settings{}).empty());
 for(auto mode:{"off","FIFO","","vrr"}){bool bad=false;try{presentation_environment(Settings{{"present_mode",mode}});}catch(...){bad=true;}assert(bad);}
 for(auto n:{"9","-1","","10000000000000000000","1.5","auto"}){bool bad=false;try{presentation_environment(Settings{{"frame_latency",n}});}catch(...){bad=true;}assert(bad);}
 std::map<std::wstring,std::wstring> wide{{L"present_mode",L"mailbox"},{L"frame_latency",L"2"}};
 assert(presentation_environment(wide).at(L"PS2_PRESENT_MODE")==L"mailbox");
 // Only valid retired metadata can be read, never re-exported as a setting.
 const auto old=parse("[launcher]\nscale=4\nrenderer=pcsx2\nrender_percent=125\n");
 assert(old.at("scale")=="4" && old.at("renderer")=="pcsx2");
 const auto retired=native_video_settings(old);
 assert(retired.at("render_percent")=="125" && !retired.count("renderer") && !retired.count("scale"));
 assert(native_video_settings(parse("[launcher]\nscale=1\n")).empty());
 for(auto setting:{"scale=7","renderer=1","iso=1"}){bool bad=false;try{parse(std::string("[launcher]\n")+setting+"\n");}catch(...){bad=true;}assert(bad);}
 assert(video_patch(Video{}).at("render_percent")=="100");
 const fs::path path=argv[1];Settings saved{{"present_mode","fifo"},{"frame_latency","2"},{"fps_limit","60"},{"no_limit","0"}};
 atomic_ini(path,saved);auto current=read_player(path);Video v;v.fps=170;
 const auto result=save_video(path,current,v);assert(result.at("present_mode")=="fifo"&&result.at("frame_latency")=="2"&&result.at("no_limit")=="0");
}
'''
    src=tmp_path/'check.cpp';src.write_text(code.replace('/*ENVIRONMENT*/',envsource).replace('/*INSTALL*/',install));exe=tmp_path/'check'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),str(src),'-o',str(exe)],check=True)
    subprocess.run([str(exe),str(tmp_path/'player.ini')],check=True)

def test_canonical_settings_owner():
    assert (ROOT/'native/at1_player_settings.hpp').is_file()
    assert not (ROOT/'upstream/runtime/host/at1_player_settings.hpp').exists()
