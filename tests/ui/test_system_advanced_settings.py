from pathlib import Path
import subprocess
ROOT=Path(__file__).resolve().parents[2]
def test_real_host_advanced_transaction(tmp_path):
    source=(ROOT/'upstream/runtime/host/window.cpp').read_text()
    start=source.index('            const bool page_request=',source.index('void service_system_settings()'))
    end=source.index('\n        }\n        page::host_complete',start)
    route=source[start:end]
    code=r'''
#include "settings.hpp"
#include "at1_system_menu.hpp"
#include <cassert>
namespace page=ps2::at1_system_menu;

bool select_audio_output(host_settings::Video&,int,std::string&){return false;} // audio selector covered by its own actual-route test
host_settings::Session g_settings;bool g_system_settings=false,g_system_advanced=false,g_system_audio=false,g_system_audio_levels=false,g_system_packs=false;
unsigned calls=0;
host_settings::Video live;
bool setter(const host_settings::Video& target,std::string&){++calls;live=target;return true;}
bool edit_player_setting(page::Command action,int){
 if(action==page::Command::begin){g_settings.edit();return true;}
 if(action==page::Command::apply)return g_settings.apply(100,setter);
 if(action==page::Command::cancel)return g_settings.cancel(setter);
 return false;
}
bool run(page::Command command,int step=1){page::HostRequest request{1,command,step};bool accepted=false;
/*ROUTE*/
return accepted;}
int main(int argc,char**argv){
 assert(argc==2);g_settings.path=argv[1];g_settings.current.present_mode=0;g_settings.current.frame_latency=0;
 at1_player_settings::atomic_ini(g_settings.path,at1_player_settings::video_patch(g_settings.current));
 assert(run(page::Command::begin)&&g_system_settings&&!g_system_advanced);
 assert(!run(page::Command::present_mode));
 assert(run(page::Command::advanced)&&g_system_advanced);
 assert(run(page::Command::present_mode)&&g_settings.draft.present_mode==1);
 assert(run(page::Command::frame_latency)&&g_settings.draft.frame_latency==1);
 assert(calls==0); // no live swap-chain change while editing
 assert(!g_settings.restart_only());
 const auto before=at1_player_settings::read_player(g_settings.path);
 assert(run(page::Command::apply)&&g_settings.preview&&calls==1&&live.present_mode==1&&live.frame_latency==1);
 assert(at1_player_settings::read_player(g_settings.path)==before);
 assert(run(page::Command::apply)&&!g_settings.preview&&calls==1&&g_settings.current.present_mode==1);
 assert(g_settings.note=="Settings saved.");
 auto saved=at1_player_settings::read_player(g_settings.path);
 assert(saved.at("present_mode")=="fifo"&&saved.at("frame_latency")=="1");
 assert(run(page::Command::basic)&&!g_system_advanced);
 assert(run(page::Command::advanced));assert(run(page::Command::present_mode,-1)&&g_settings.draft.present_mode==0);
 g_settings.draft.fps=120; // A mixed draft still locks navigation and edits during preview.
 assert(!g_settings.restart_only());
 assert(run(page::Command::apply)&&g_settings.preview&&calls==2&&live.present_mode==0);
 assert(!run(page::Command::present_mode)&&g_settings.draft.present_mode==0);
 assert(!run(page::Command::basic)&&g_system_advanced);
 assert(run(page::Command::cancel)&&!g_system_settings&&!g_system_advanced&&g_settings.current.present_mode==1);
 assert(at1_player_settings::read_player(g_settings.path)==saved&&calls==3&&live.present_mode==1&&live.frame_latency==1);
 // The player-facing pages must not expose the two driver tuning knobs.
 using C=page::Command;
 page::HostView view;
 view.unchanged=true;
 const auto root=at1::pc_settings::layout(view);
 assert((root.count==5 && root.actions[0]==C::display && root.actions[1]==C::audio && root.actions[2]==C::controls));
 view.advanced=true;
 const auto game=at1::pc_settings::layout(view);
 assert(game.count==4 && game.actions[0]==C::aspect && game.actions[1]==C::language && game.actions[2]==C::cursor);
 view.audio=true;
 const auto screen=at1::pc_settings::layout(view);
 const std::array expected_screen{C::resolution,C::fullscreen,C::render_percent,C::fps,C::basic};
 assert(screen.count==expected_screen.size() && std::equal(expected_screen.begin(),expected_screen.end(),screen.actions.begin()));
 static_assert(page::command_route(static_cast<C>(34))==page::CommandRoute::unavailable);
 static_assert(page::command_descriptor(static_cast<C>(34))==nullptr);
 assert(!run(static_cast<C>(34)));
 using player=at1_player_settings::Language;
 g_settings.boot.language=player::japanese;g_settings.current.language=player::japanese;
 assert(run(page::Command::begin)&&!run(page::Command::language));
 assert(run(page::Command::advanced));
 assert(!run(page::Command::language)&&g_settings.note=="Russian package unavailable");
 g_settings.russian_available=true;
 assert(run(page::Command::language)&&g_settings.draft.language==player::russian_opening&&g_settings.restart_only());
 assert(run(page::Command::cancel)&&g_settings.current.language==player::japanese);
 assert(at1_player_settings::read_player(g_settings.path)==saved);
 assert(run(page::Command::begin)&&run(page::Command::advanced)&&run(page::Command::language)&&run(page::Command::apply));
 saved=at1_player_settings::read_player(g_settings.path);
 assert(saved.at("language")=="ru-opening"&&g_settings.boot.language==player::japanese);
 assert(g_settings.note=="Saved. Restart to apply."&&calls==3);
 // Reconstruct the next boot snapshot from the persisted language key.
 g_settings.boot.language=g_settings.current.language=at1_player_settings::language(saved.at("language"));
 assert(run(page::Command::cancel)&&run(page::Command::begin)&&run(page::Command::advanced));
 assert(run(page::Command::language)&&g_settings.draft.language==player::japanese&&g_settings.restart_only());
 assert(run(page::Command::apply)&&at1_player_settings::read_player(g_settings.path).at("language")=="japanese");
 assert(g_settings.boot.language==player::russian_opening&&calls==3);
 // Saving an unrelated live setting during an explicit one-run Russian boot
 // must preserve the previously selected Japanese language.
 assert(run(page::Command::cancel));
 g_settings.boot.language=g_settings.current.language=player::russian_opening;
 assert(run(page::Command::begin));g_settings.draft.fps=120;
 assert(run(page::Command::apply)&&g_settings.preview);
 assert(run(page::Command::apply)&&!g_settings.preview&&calls==4);
 assert(at1_player_settings::read_player(g_settings.path).at("language")=="japanese");

 // The installed walls row belongs to Content packs and uses the
 // restart transaction. Original, cancellation, and old INI keys survive.
 using walls=at1_player_settings::WallTextures;
 assert(run(page::Command::cancel)&&run(page::Command::begin)&&run(page::Command::advanced));
 assert(!run(page::Command::wall_textures));
 assert(run(page::Command::cancel));
 saved=at1_player_settings::read_player(g_settings.path);
 saved["textures"]="legacy custom textures";
 at1_player_settings::atomic_ini(g_settings.path,saved);
 g_settings.boot.wall_textures=g_settings.current.wall_textures=walls::original;
 assert(run(page::Command::begin)&&!run(page::Command::wall_textures));
 assert(run(page::Command::advanced)&&!run(page::Command::wall_textures));
 assert(run(page::Command::display)); g_system_packs=true;
 assert(run(page::Command::wall_textures)&&g_settings.draft.wall_textures==walls::installed&&g_settings.restart_only());
 assert(run(page::Command::cancel)&&at1_player_settings::read_player(g_settings.path)==saved);
 assert(run(page::Command::begin)&&run(page::Command::display)); g_system_packs=true;
 assert(run(page::Command::wall_textures));
 assert(run(page::Command::apply)&&!g_settings.preview&&calls==4);
 saved=at1_player_settings::read_player(g_settings.path);
 assert(saved.at("wall_textures")=="installed"&&saved.at("textures")=="legacy custom textures");
 assert(g_settings.boot.wall_textures==walls::original&&g_settings.note=="Saved. Restart to apply.");
 g_settings.boot.wall_textures=g_settings.current.wall_textures=at1_player_settings::wall_textures(saved.at("wall_textures"));
 assert(run(page::Command::cancel)&&run(page::Command::begin)&&run(page::Command::display)); g_system_packs=true;
 assert(run(page::Command::wall_textures)&&run(page::Command::apply));
 assert(at1_player_settings::read_player(g_settings.path).at("wall_textures")=="original"&&calls==4);
 // Queue latency remains a separate transaction from the one output FPS cap.
 // Draft edits, preview, focus loss and cancellation cannot silently change it.
 using namespace at1_player_settings;
 for(const int fps : {0,70,117,144,165,239}) {
     auto video=g_settings.current;video.fps=fps;
     assert(video_patch(video).at("fps_limit")==std::to_string(fps));
 }
 assert(run(page::Command::cancel)&&run(page::Command::begin));
 assert(!run(page::Command::frame_latency));
 assert(run(page::Command::advanced));
 const auto persisted = read_player(g_settings.path);
 const int cap = g_settings.current.fps;
 assert(g_settings.current.frame_latency==1);
 for (int latency : {2,3,4,5,6,7,8,0,1}) {
     assert(run(page::Command::frame_latency));
     assert(g_settings.draft.frame_latency==latency && g_settings.draft.fps==cap && calls==4);
 }
 assert(run(page::Command::frame_latency,-1) && g_settings.draft.frame_latency==0);
 assert(run(page::Command::cancel) && calls==4 && read_player(g_settings.path)==persisted);
 assert(run(page::Command::begin)&&run(page::Command::advanced));
 assert(run(page::Command::frame_latency,-1));
 assert(run(page::Command::apply)&&g_settings.preview&&live.frame_latency==0&&live.fps==cap);
 assert(read_player(g_settings.path)==persisted&&!run(page::Command::frame_latency));
 assert(g_settings.tick(101,false,setter) && live.frame_latency==1 && live.fps==cap);
 assert(read_player(g_settings.path)==persisted);
 assert(run(page::Command::frame_latency,-1));
 assert(run(page::Command::apply)&&run(page::Command::apply)&&g_settings.current.frame_latency==0);
 auto expected = persisted; expected["frame_latency"]="0";
 assert(read_player(g_settings.path)==expected);
 assert(run(page::Command::frame_latency) && run(page::Command::apply));
 assert(live.frame_latency==1 && live.fps==cap);
 assert(run(page::Command::cancel) && live.frame_latency==0 && read_player(g_settings.path)==expected);
 for(auto invalid : {"", "00", "09", "9", "-1", "+1", "1 frame", "1.0"}) {
     bool refused = false;
     try { (void)presentation_environment(Settings{{"frame_latency",invalid}}); }
     catch(const std::runtime_error&) { refused = true; }
     assert(refused);
 }
}
'''
    src=tmp_path/'advanced.cpp';src.write_text(code.replace('/*ROUTE*/',route));exe=tmp_path/'advanced'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all',
                    '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(src),'-o',str(exe)],check=True)
    subprocess.run([str(exe),str(tmp_path/'player.ini')],check=True)
