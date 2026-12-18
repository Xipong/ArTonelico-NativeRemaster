#include "at1_player_settings.hpp"
#include <cassert>
#include <iostream>
using namespace at1_player_settings;
int main(int argc,char**argv){
 assert(argc==2);const auto file=fs::path(argv[1])/"player-settings.ini";
 // The final output trim is a launch option only.
 assert(!ini_key("master_volume"));
 assert(audio_environment(Settings{{"master_volume","25"}}).at("PS2_MASTER_VOLUME")=="25");
 // The installed soundtrack path is canonical UTF-8, not an ANSI path or a
 // filename stem. Selecting the original soundtrack keeps the installed pack.
 const std::string path="music-pack/Музыка 音楽/album manifest.txt";
 Settings original{{"profile","custom"},{"music_pack",path},{"audio_mode","direct"},{"soundtrack","installed"}};
 atomic_ini(file,original);const auto saved=read_player(file);assert(saved==original);
 // Unknown snapshots preserve audio/asset settings on unrelated video saves.
 Video video;video.width=2560;video.height=1440;video.fps=120;video.render_percent=150;
 const auto with_video=save_video(file,saved,video);
 assert(with_video.at("music_pack")==path&&with_video.at("audio_mode")=="direct"&&with_video.at("soundtrack")=="installed");
 // An unapplied draft is local; changing soundtrack/audio controls must not
 // erase the pack or write until the canonical save boundary is reached.
 auto draft=video;draft.audio_mode=0;draft.soundtrack=Soundtrack::original;
 const auto staged=video_patch(draft);
 assert(staged.at("audio_mode")=="adaptive"&&staged.at("soundtrack")=="original"&&!staged.count("music_pack"));
 assert(read_player(file)==with_video);
 const auto original_soundtrack=save_video(file,with_video,draft,&video);
 assert(original_soundtrack.at("music_pack")==path&&original_soundtrack.at("audio_mode")=="adaptive"&&original_soundtrack.at("soundtrack")=="original");
 assert(soundtrack(original_soundtrack.at("soundtrack"))==Soundtrack::original);
 auto installed=draft;installed.soundtrack=Soundtrack::installed;
 const auto selected=save_video(file,original_soundtrack,installed,&draft);
 assert(selected.at("soundtrack")=="installed"&&selected.at("music_pack")==path);
 assert(soundtrack(selected.at("soundtrack"))==Soundtrack::installed);
 // A menu opened before another writer selects a pack cannot overwrite it.
 auto concurrent=selected;concurrent["music_pack"]="music-pack/other/manifest.txt";atomic_ini(file,concurrent);
 bool refused=false;try{(void)save_video(file,selected,draft,&installed);}catch(const std::exception&){refused=true;}
 assert(refused&&read_player(file)==concurrent);
 assert(!player_keys.count("music_loops")&&!player_keys.count("AT1_LOSSLESS_GAME_LOOPS"));
 std::cout<<"native soundtrack selection, UTF-8 persistence, canceled draft, unrelated saves and concurrent pack change PASS\n";
}
