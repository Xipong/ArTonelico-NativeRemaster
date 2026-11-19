#include "at1_resource_selection.hpp"
#include "at1_player_settings.hpp"
#include <cassert>
#include <iostream>

namespace selection=at1::resource_selection;
namespace fs=std::filesystem;
void save(const fs::path &path,const std::string &text) {
    fs::create_directories(path.parent_path());std::ofstream file(path,std::ios::binary);file<<text;
}
int main(int argc,char **argv) {
    assert(argc==2);const auto root=fs::path(argv[1]);fs::create_directories(root);
    const auto pack=root/"sources.at1pack";
    const std::string header="AT1_RESOURCE_SOURCES_V1\n";
    const auto rejected=[&](const std::string &rows) {
        save(pack,header+rows);bool failed=false;
        try{(void)selection::Pack::load(pack);}catch(const std::exception &){failed=true;}
        assert(failed);
    };
    save(root/"text/story.at1ru","synthetic decoder-owned text");
    save(root/"text/basic.at1ui","synthetic decoder-owned UI");
    save(root/"text/edit.at1text","synthetic decoder-owned editable text");
    save(root/"music/manifest.txt","synthetic decoder-owned music");
    save(root/"original","quoted name is a file, not a directive");
    fs::create_directory(root/"art");fs::create_directory(root/"locale");
    const std::string selected="text \"text/story.at1ru\"\nui_text \"text/basic.at1ui\"\ntext_edits \"text/edit.at1text\"\ntextures \"art\"\ntexture_locale \"locale\"\nmusic \"music/manifest.txt\"\n";
    save(pack,header+selected);
    const auto first=selection::Pack::load(pack);
    assert(first.source(selection::Slot::text).path==root/"text/story.at1ru");
    assert(first.source(selection::Slot::textures).path==root/"art");
    assert(!first.source(selection::Slot::texture_fixes).replaced());
    const auto environment=first.environment();
    assert(environment.size()==selection::slots.size());
    assert(environment.at("AT1_LOSSLESS_MUSIC")==selection::utf8_path(root/"music/manifest.txt"));
    assert(environment.at("PS2_AT1_TEXTURE_FIXES_ROOT").empty());
    at1_player_settings::Settings settings{{"resource_pack","sources.at1pack"},{"textures","previous"},
        {"music_pack","old"},{"text_source","unrelated"},{"battle_text","old"},{"native_battle_names","1"}};
    first.apply_settings(settings);
    assert(settings.at("textures")==selection::utf8_path(root/"art"));
    assert(settings.at("text_edits")==selection::utf8_path(root/"text/edit.at1text"));
    assert(settings.at("battle_text")=="off" && !settings.contains("native_battle_names"));
    assert(settings.at("text_mode")=="present" && !settings.contains("text_source"));
    // Omitted sources stay original even after a previous selected pack.
    save(pack,header+"music original\ntextures original\n");
    const auto original=selection::Pack::load(pack);original.apply_settings(settings);
    for(const auto &[key,value]:original.environment()){(void)key;assert(value.empty());}
    assert(settings.at("textures").empty() && settings.at("music_pack").empty());
    assert(settings.at("text_package").empty() && settings.at("text_edits")=="off");
    assert(!settings.contains("text_mode") && !settings.contains("text_proportional"));
    // The already admitted source choice is immutable across manifest edits.
    assert(first.environment()==environment);
    save(pack,"\xef\xbb\xbf"+header+"# Unicode + whitespace\r\ntext \"original\"\r\n");
    assert(selection::Pack::load(pack).source(selection::Slot::text).path==root/"original");
    save(root/fs::path(u8"музыка/трек.txt"),"music");
    save(pack,header+"music \"музыка/трек.txt\"\n");
    assert(selection::Pack::load(pack).source(selection::Slot::music).replaced());
    for(const auto &rows:{"text \"missing\"\n", "textures \"original\"\n", "text \"art\"\n",
        "music \"../original\"\n", "music \"/tmp/source\"\n", "music \"C:/source\"\n",
        "music \"./original\"\n", "music \"\"\n", "music unquoted\n", "unknown original\n",
        "music original\nmusic original\n", "music original extra\n", "ui_text \"text/basic.at1ui\"\n",
        "text_edits \"text/edit.at1text\"\n", "battle_text \"original\"\n"})rejected(rows);
    rejected(std::string(4097,'#'));
    rejected(std::string(65537,'#'));
    rejected(std::string("music \"")+char(0xff)+"\"\n");
    rejected(std::string("# zero\0byte",11));
#ifndef _WIN32
    fs::create_symlink(root/"original",root/"link");rejected("music \"link\"\n");
    fs::create_directory_symlink(root/"text",root/"linked-dir");rejected("text \"linked-dir/story.at1ru\"\n");
#endif
    assert(!selection::select({}).replaced());
    assert(selection::select(root/"original").replaced());
    bool relative=false;try{(void)selection::select("relative");}catch(...){relative=true;}assert(relative);
    assert(at1_player_settings::parse("[launcher]\nresource_pack=packs/test.at1pack\n").at("resource_pack")=="packs/test.at1pack");
    assert(at1_player_settings::player_keys.contains("resource_pack"));
    std::cout<<"resource source choices PASS: pack/original, handoff, snapshot, UTF-8, bounds, links, traversal\n";
}
