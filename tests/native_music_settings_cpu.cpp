#include "at1_player_settings.hpp"
#include <cassert>
#include <iostream>
using namespace at1_player_settings;
int main(int argc,char**argv){
 assert(argc==2);const auto file=fs::path(argv[1])/"player-settings.ini";
 Settings original{{"profile","desktop-fhd"}};
 auto candidate=original;apply_audio_selection(candidate,false,std::string{},false);
 assert(!candidate.count("music_pack")&&candidate.at("audio_mode")=="adaptive");
 atomic_ini(file,candidate);assert(read_player(file)==candidate);
 // Unicode and spaces are persisted as UTF-8, not an ANSI path or a filename stem.
 const std::string path="music-pack/Музыка 音楽/album manifest.txt";
 apply_audio_selection(candidate,true,path,true);atomic_ini(file,candidate);
 const auto saved=read_player(file);assert(saved.at("music_pack")==path&&saved.at("audio_mode")=="direct");
 auto canceled=saved;apply_audio_selection(canceled,true,std::string{},false);
 assert(read_player(file)==saved); // staged dialog cancellation never writes
 auto untouched=saved;apply_audio_selection(untouched,false,std::string{},true);
 assert(untouched==saved); // canceled picker/untouched field does not erase the pack
 // Saving unrelated in-game video controls keeps launcher audio keys intact.
 Video video;video.width=2560;video.height=1440;video.fps=120;video.scale=6;
 const auto with_video=save_video(file,saved,video);
 assert(with_video.at("music_pack")==path&&with_video.at("audio_mode")=="direct");
 candidate=with_video;apply_audio_selection(candidate,true,std::string{},false);
 atomic_ini(file,candidate);const auto reset=read_player(file);
 assert(reset.count("music_pack")&&reset.at("music_pack").empty()&&reset.at("audio_mode")=="adaptive");
 // The exact same selection helper handles the Win32 UTF-16 control strings.
 std::map<std::wstring,std::wstring> wide;
 const std::wstring wide_path=L"C:\\Музыка 音楽\\album manifest.txt";
 apply_audio_selection(wide,true,wide_path,true);
 assert(wide.at(L"music_pack")==wide_path&&wide.at(L"audio_mode")==L"direct");
 apply_audio_selection(wide,false,std::wstring{},false);assert(wide.at(L"music_pack")==wide_path);
 assert(!player_keys.count("music_loops")&&!player_keys.count("AT1_LOSSLESS_GAME_LOOPS"));
 std::cout<<"native music selection, UTF-8 persistence, cancel/reset and video-save preservation PASS\n";
}
