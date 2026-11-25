"""Execute the actual launcher source-selection blocks with portable OS paths."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]

class ResourcePackLauncher(unittest.TestCase):
    def test_removed_resource_side_doors(self):
        source=(ROOT/'native/port_launcher.cpp').read_text()
        sanitize=source[source.index('bool replaced_environment('):
                        source.index('Settings current_environment()')]
        self.assertNotIn('GetEnvironmentVariableW(L"AT1_LOSSLESS_MUSIC"',source)
        self.assertNotIn('L"--text-source"',source)
        settings=(ROOT/'native/at1_player_settings.hpp').read_text()
        self.assertNotIn('"text_source"',settings)
        code=r'''
#include <cassert>
#include <cwctype>
#include <string>
using W=std::wstring;
W lower(W value){for(auto &c:value)c=static_cast<wchar_t>(std::towlower(c));return value;}
'''+sanitize+r'''
int main(){
    assert(replaced_environment(L"AT1_LOSSLESS_MUSIC"));
    assert(replaced_environment(L"At1_Lossless_Music"));
    assert(replaced_environment(L"PS2_AT1_TEXT_SOURCE"));
    assert(replaced_environment(L"PS2_AT1_SAVE_BG_LOCALE"));
    assert(!replaced_environment(L"SteamAppId"));
    assert(!replaced_environment(L"SDL_GAMECONTROLLERCONFIG"));
}
'''
        with tempfile.TemporaryDirectory(prefix='at1-source-env-') as temporary:
            work=Path(temporary);cpp=work/'env.cpp';cpp.write_text(code)
            binary=work/'env'
            subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-Wall','-Wextra','-Werror',
                            str(cpp),'-o',str(binary)],check=True,timeout=90)
            subprocess.run([str(binary)],check=True,timeout=30)

    def test_single_manifest_owns_source_handoff_and_cli_conflicts(self):
        source=(ROOT/'native/port_launcher.cpp').read_text()
        selection=source[source.index('    std::optional<at1::resource_selection::Pack> sources;'):
                         source.index('    if (p.language == L"ru-opening" && !sources)')]
        handoff=source[source.index('    if (sources) {\n        // One complete source snapshot:'):
                       source.index('    p.args = {p.runner, p.boot_elf')]
        start=source.index('    Settings settings = store.merge(defaults, cli);')
        conflicts=source[source.index('    if (settings.count(L"resource_pack")',start):
                         source.index('    if (no_hd) settings[L"textures"]',start)]
        self.assertIn('{L"--resource-pack", L"resource_pack"}',source)
        code=r'''
#include "at1_resource_selection.hpp"
#include <cassert>
#include <iostream>
#include <optional>
namespace fs=std::filesystem;
using W=std::wstring;using Settings=std::map<W,W>;
void require(bool ok,const std::string &why){if(!ok)throw std::runtime_error(why);}
// This fixture uses ASCII fixture paths. UTF-8 paths are tested by the common
// selector; actual Windows Unicode conversion remains in the full launcher.
W wide(const std::string &text){return {text.begin(),text.end()};}
std::string utf8(const W &text){return {text.begin(),text.end()};}
W join(const W &root,const W &leaf){return (fs::path(root)/fs::path(leaf)).lexically_normal().wstring();}
void no_reparse(const W &path){at1::resource_selection::no_links(fs::path(path));}
bool within(const W &child,const W &parent){return child==parent || child.starts_with(parent+L"/");}
struct Plan{W data;Settings environment;};
struct Result{Plan plan;Settings settings;bool selected;};
Result run(const W &root,Settings settings){Plan p;p.data=join(root,L"user-data");
'''+selection+r'''
    for(const auto &slot:at1::resource_selection::slots)p.environment[wide(slot.environment)]=L"previous-selection";
'''+handoff+r'''
    return {p,settings,bool(sources)};
}
void command(Settings settings,Settings cli,bool no_hd){
'''+conflicts+r'''
}
void write(const fs::path &path,const std::string &text){fs::create_directories(path.parent_path());std::ofstream out(path);out<<text;}
int main(int argc,char **argv){
    assert(argc==2);const fs::path root=argv[1];fs::create_directories(root/"art");
    write(root/"text/story.at1ru","text");write(root/"music/manifest.txt","music");
    write(root/"movie/campaign.at1fmv","movie");
    write(root/"save/art phase.at1savebg","save backgrounds");
    const std::string header="AT1_RESOURCE_SOURCES_V1\n";
    write(root/"selected.at1pack",header+"text \"text/story.at1ru\"\ntextures \"art\"\nmusic \"music/manifest.txt\"\nmovie_subtitles \"movie/campaign.at1fmv\"\nsave_backgrounds \"save/art phase.at1savebg\"\n");
    write(root/"original.at1pack",header);
    write(root/"stock-save-bg.at1pack",header+"save_backgrounds original\n");
    auto active=run(root.wstring(),{{L"resource_pack",L"selected.at1pack"},{L"textures",L"old-art"},{L"music_pack",L"old-music"}});
    assert(active.selected && active.settings.at(L"textures")== (root/"art").wstring());
    assert(active.plan.environment.at(L"PS2_AT1_TEXT_PACKAGE")== (root/"text/story.at1ru").wstring());
    assert(active.plan.environment.at(L"AT1_LOSSLESS_MUSIC")== (root/"music/manifest.txt").wstring());
    assert(active.plan.environment.at(L"PS2_AT1_MOVIE_SUBTITLES")== (root/"movie/campaign.at1fmv").wstring());
    assert(active.plan.environment.at(L"PS2_AT1_SAVE_BG_LOCALE")== (root/"save/art phase.at1savebg").wstring());
    assert(active.plan.environment.at(L"PS2_AT1_TEXTURE_LOCALE_ROOT").empty());
    auto original=run(root.wstring(),{{L"resource_pack",L"original.at1pack"},{L"music_pack",L"old-music"}});
    const auto owner=L"PS2_PLAYER_MANIFEST_OWNS_PACKS";
    assert(original.selected && original.plan.environment.at(owner)==L"1" && active.plan.environment.at(owner)==L"1");
    for(const auto &[key,value]:original.plan.environment)if(key!=owner)assert(value.empty());
    assert(run(root.wstring(),{{L"resource_pack",L"stock-save-bg.at1pack"}}).plan.environment.at(L"PS2_AT1_SAVE_BG_LOCALE").empty());
    const auto loose=run(root.wstring(),{});assert(!loose.selected && loose.plan.environment.at(owner)==L"0");
    command({{L"resource_pack",L"selected.at1pack"}},{{L"resource_pack",L"selected.at1pack"}},false);
    command({{L"resource_pack",L""}},{{L"textures",L"explicit-art"}},false);
    for(const auto *key:{L"textures",L"music_pack",L"text_package",L"ui_text_package",L"text_edits",L"battle_text",L"native_labels_package",L"native_battle_names",L"native_battle_commands"}){
        bool refused=false;try{command({{L"resource_pack",L"selected.at1pack"}},{{key,L"value"}},false);}catch(...){refused=true;}assert(refused);
    }
    bool refused=false;try{command({{L"resource_pack",L"selected.at1pack"}},{},true);}catch(...){refused=true;}assert(refused);
    write(root/"user-data/bad.txt","selected source cannot overlap save storage");
    write(root/"overlap.at1pack",header+"music \"user-data/bad.txt\"\n");
    refused=false;try{run(root.wstring(),{{L"resource_pack",L"overlap.at1pack"}});}catch(...){refused=true;}assert(refused);
    write(root/"overlap.at1pack",header+"save_backgrounds \"user-data/bad.txt\"\n");
    refused=false;try{run(root.wstring(),{{L"resource_pack",L"overlap.at1pack"}});}catch(...){refused=true;}assert(refused);
    std::cout<<"resource launcher source snapshot/clear/CLI conflict/overlap PASS\n";
}
'''
        with tempfile.TemporaryDirectory(prefix='at1-resource-launcher-') as temporary:
            work=Path(temporary);cpp=work/'launcher.cpp';cpp.write_text(code)
            binary=work/'launcher'
            subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
                '-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),
                str(cpp),'-o',str(binary)],check=True,timeout=90)
            result=subprocess.run([str(binary),str(work/'pack')],text=True,capture_output=True,timeout=30)
            self.assertEqual(result.returncode,0,result.stdout+result.stderr)
            self.assertIn('resource launcher source snapshot/clear/CLI conflict/overlap PASS',result.stdout)

if __name__=='__main__':unittest.main()
