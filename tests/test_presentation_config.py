from pathlib import Path
import subprocess
import re
ROOT=Path(__file__).resolve().parents[1]
def test_real_presentation_config(tmp_path):
    launcher=(ROOT/'native/port_launcher.cpp').read_text()
    assert '{L"--present-mode", L"present_mode"}' in launcher
    assert '{L"--frame-latency", L"frame_latency"}' in launcher
    assert 'at1_player_settings::presentation_environment(settings,p.renderer)' in launcher
    assert 'p.environment.insert(presentation.begin(),presentation.end());' in launcher
    envsource=launcher[launcher.index('std::vector<wchar_t> environment('):launcher.index('void mkdir_owned(')]
    code=r'''
#include "at1_player_settings.hpp"
#include <cassert>
#include <cwchar>
namespace child_env {
using W=std::wstring;using Settings=std::map<W,W>;
struct Plan{Settings environment;};
void require(bool b,const std::string&s){if(!b)throw std::runtime_error(s);}
W lower(W s){for(auto&c:s)if(c>=L'A'&&c<=L'Z')c+=32;return s;}
wchar_t inherited[]=L"PS2_PRESENT_MODE=mailbox\0PS2_FRAME_LATENCY=8\0SteamAppId=123\0";
wchar_t* GetEnvironmentStringsW(){return inherited;}
void FreeEnvironmentStringsW(wchar_t*){}
/*ENVIRONMENT*/
Settings read(const Plan&p){auto block=environment(p);Settings out;for(auto at=block.data();*at;at+=wcslen(at)+1){W item(at);auto eq=item.find(L'=');out[item.substr(0,eq)]=item.substr(eq+1);}return out;}
}
using namespace at1_player_settings;
int main(int argc,char**argv){
 assert(argc==2);
 const auto automatic=child_env::read({});assert(!automatic.count(L"ps2_present_mode")&&!automatic.count(L"ps2_frame_latency")&&automatic.at(L"steamappid")==L"123");
 const auto explicitMode=child_env::read({presentation_environment(std::map<std::wstring,std::wstring>{{L"present_mode",L"fifo"},{L"frame_latency",L"1"}},std::wstring(L"native"))});
 assert(explicitMode.at(L"ps2_present_mode")==L"fifo"&&explicitMode.at(L"ps2_frame_latency")==L"1");
 for(auto mode:{"auto","fifo","mailbox","immediate","relaxed"})for(int n=0;n<=8;++n){
  Settings s{{"present_mode",mode},{"frame_latency",std::to_string(n)},{"no_limit","0"}};
  auto env=presentation_environment(s,std::string("native"));
  assert(env.count("PS2_PRESENT_MODE")==unsigned(std::string(mode)!="auto"));
  assert(env.count("PS2_FRAME_LATENCY")==unsigned(n!=0));
  if(n)assert(env.at("PS2_FRAME_LATENCY")==std::to_string(n));
  if(std::string(mode)!="auto")assert(env.at("PS2_PRESENT_MODE")==mode);
  assert(!env.count("PS2_NO_LIMIT")&&!env.count("PS2_PRESENT_FPS"));
  assert(parse(serialize(s))==s);
 }
 assert(presentation_environment(Settings{},std::string("native")).empty());
 assert(presentation_environment(Settings{},std::string("pcsx2")).empty());
 for(auto mode:{"off","FIFO","","vrr"}){bool bad=false;try{presentation_environment(Settings{{"present_mode",mode}},std::string("native"));}catch(...){bad=true;}assert(bad);}
 for(auto n:{"9","-1","","10000000000000000000","1.5","auto"}){bool bad=false;try{presentation_environment(Settings{{"frame_latency",n}},std::string("native"));}catch(...){bad=true;}assert(bad);}
 for(auto s:{Settings{{"present_mode","fifo"}},Settings{{"frame_latency","1"}}}){bool bad=false;try{presentation_environment(s,std::string("pcsx2"));}catch(...){bad=true;}assert(bad);}
 std::map<std::wstring,std::wstring> wide{{L"present_mode",L"mailbox"},{L"frame_latency",L"2"}};
 assert(presentation_environment(wide,std::wstring(L"native")).at(L"PS2_PRESENT_MODE")==L"mailbox");
 const fs::path path=argv[1];Settings saved{{"present_mode","fifo"},{"frame_latency","2"},{"fps_limit","60"},{"no_limit","0"}};
 atomic_ini(path,saved);auto current=read_player(path);Video v;v.fps=170;
 const auto result=save_video(path,current,v);assert(result.at("present_mode")=="fifo"&&result.at("frame_latency")=="2"&&result.at("no_limit")=="0");
}
'''
    src=tmp_path/'check.cpp';src.write_text(code.replace('/*ENVIRONMENT*/',envsource));exe=tmp_path/'check'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),str(src),'-o',str(exe)],check=True)
    subprocess.run([str(exe),str(tmp_path/'player.ini')],check=True)

def test_frontend_fields_and_mirror():
    assert (ROOT/'native/at1_player_settings.hpp').read_bytes()==(ROOT/'upstream/runtime/host/at1_player_settings.hpp').read_bytes()
    gui=(ROOT/'native/at1_launcher_frontend.cpp').read_text()
    for token in ['present_mode_id','frame_latency_id','next[L"present_mode"]','next[L"frame_latency"]']:
        assert token in gui
    assert 'режим использует fallback backend' in gui


def test_settings_scroll_extent_matches_layout_height():
    gui=(ROOT/'native/at1_launcher_frontend.cpp').read_text()
    # Device/audio rows extend the layout. Check agreement, not an obsolete
    # fixed pixel height from before those controls were added.
    extent=re.search(r'int extent\s*=\s*px\((\d+)\)',gui)
    layout=re.search(r'size\(settings,\s*\d+,\s*(\d+)\)',gui)
    assert extent and layout
    assert int(extent.group(1))==int(layout.group(1))>0
