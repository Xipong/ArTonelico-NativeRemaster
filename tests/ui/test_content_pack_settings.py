"""Content pack settings use the existing native menu and restart transaction."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class ContentPackSettings(unittest.TestCase):
    def test_manifest_disables_only_the_loose_pack_picker(self):
        # Exercise the actual host half of the launcher's source handoff; the
        # policy is latched per PLAYER process, not per call to the settings UI.
        window=(ROOT/"upstream/runtime/host/window.cpp").read_text()
        start=window.index('bool content_packs_available() {')
        gate=window[start:window.index('\n}', start)+2]
        source=r'''
#include <cassert>
#include <cstdlib>
#include <string>
namespace ps2::os { std::string env(const char *key) {
    const auto p=std::getenv(key); return p?p:"";
} }
struct { std::string path; } g_settings;
#define _WIN32 1
#define AT1_EMBEDDED_PLAYER 1
#define PS2_GPU 1
'''+gate+r'''
int main(int argc,char **argv) {
    assert(argc==2 && !content_packs_available());
    g_settings.path="player-settings.ini";
    assert(content_packs_available()==(argv[1][0]=='1'));
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            cpp=Path(tmp)/'gate.cpp'; exe=Path(tmp)/'gate'; cpp.write_text(source)
            subprocess.run([os.environ.get('CXX','c++'),'-std=c++20',str(cpp),'-o',str(exe)],check=True,timeout=60)
            for manifest,available in [('1','0'),('0','1')]:
                subprocess.run([str(exe),available],env={**os.environ,'PS2_PLAYER_MANIFEST_OWNS_PACKS':manifest},check=True)

    def test_native_page_routes_and_preserves_transaction(self):
        compiler = os.environ.get("CXX") or shutil.which("c++")
        if not compiler:
            self.skipTest("C++20 compiler unavailable")
        source = r'''
#include "at1_system_menu.hpp"
#include "settings.hpp"
#include <cassert>
#include <filesystem>
int main(int argc, char **argv) {
    namespace menu=ps2::at1_system_menu;
    namespace ui=at1::pc_settings;
    using C=menu::Command;
    assert(argc==2);
    menu::HostView view;
    view.unchanged=true;
    const auto root=ui::layout(view);
    assert(root.count==5 && root.actions[4]==C::cancel);
    view.packs_available=true;
    const auto with_packs=ui::layout(view);
    assert(with_packs.count==6 && with_packs.actions[4]==C::packs);
    view.packs=true;view.texture_pack_pending=true;
    const auto commands=ui::layout(view);
    assert(commands.count==5 && commands.actions[0]==C::choose_textures && commands.actions[1]==C::clear_textures);
    assert(commands.actions[2]==C::choose_music && commands.actions[3]==C::clear_music && commands.actions[4]==C::packs_back);
    assert(menu::navigation_command(commands.actions[4]));
    view.walls_available=true;
    const auto with_walls=ui::layout(view);
    assert(with_walls.count==6 && with_walls.actions[4]==C::wall_textures && with_walls.actions[5]==C::packs_back);
    view.walls_available=false;
    const auto page=ui::build(view,0);
    assert(page.rows[0]=="> Choose textures... *");
    assert(page.rows[1]=="  Use original textures");
    assert(page.rows[2]=="  Choose soundtrack...");
    assert(page.rows[4]=="  Back to basic");
    assert(page.note=="Texture change: next launch");
    std::u32string ru;
    assert(ui::russian_line(1,page.rows[0],ru) && ru.ends_with(U" *"));

    namespace prefs=at1_player_settings;
    host_settings::Session session;
    session.path=std::filesystem::path(argv[1])/"player-settings.ini";
    unsigned setters=0;
    const auto setter=[&](const host_settings::Video&,std::string&){++setters;return true;};
    const std::string texture="/packs/рисунки";
    const std::string music="/packs/музыка/manifest.txt";
    session.edit();session.draft.texture_pack=texture;session.draft.music_pack=music;
    // No writes from the chooser or draft itself.
    assert(prefs::read_player(session.path).empty());
    assert(session.restart_only() && session.apply(100,setter) && setters==0);
    assert(session.current.texture_pack==texture && session.current.music_pack==music);
    auto saved=prefs::read_player(session.path);
    assert(saved.at("textures")==texture && saved.at("music_pack")==music);
    assert(session.note=="Saved. Restart to apply.");

    session.edit();session.draft.texture_pack="/other/not-kept";
    assert(session.cancel(setter) && setters==0 && session.draft.texture_pack==texture);
    assert(prefs::read_player(session.path)==saved);

    session.edit();session.draft.texture_pack="";
    session.draft.wall_textures=prefs::WallTextures::original;
    session.draft.music_pack="";
    session.draft.soundtrack=prefs::Soundtrack::original;
    // A mixed live and restart-only edit still uses standard preview/keep.
    session.draft.fps=90;
    assert(!session.restart_only()&&session.apply(200,setter)&&session.preview&&setters==1);
    assert(prefs::read_player(session.path)==saved);
    assert(session.keep(setter));
    saved=prefs::read_player(session.path);
    assert(saved.at("textures").empty() && saved.at("music_pack").empty());
    assert(saved.at("wall_textures")=="original" && saved.at("soundtrack")=="original");

    session.edit();session.draft.music_pack=music;
    auto changed=saved;changed["language"]="ru-opening";
    prefs::atomic_ini(session.path,changed,&saved);
    assert(!session.apply(300,setter));
    assert(prefs::read_player(session.path)==changed);
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            cpp=Path(tmp)/"content-packs.cpp"
            cpp.write_text(source, encoding="utf-8")
            exe=Path(tmp)/"content-packs"
            subprocess.run([compiler,"-std=c++20","-Wall","-Wextra","-Werror",
                            "-I"+str(ROOT/"native"),"-I"+str(ROOT/"upstream/runtime/host"),
                            "-I"+str(ROOT/"upstream/runtime/runtime/include"),
                            str(cpp),"-o",str(exe)],check=True,timeout=60)
            subprocess.run([str(exe),tmp],check=True,timeout=30)

    def test_host_and_aot_use_canonical_settings(self):
        self.assertFalse((ROOT/'upstream/runtime/host/at1_player_settings.hpp').exists())
        for name in ('at1_pc_settings_model.hpp','at1_system_menu.hpp'):
            self.assertFalse((ROOT/'upstream/runtime/runtime/include'/name).exists())
        self.assertFalse((ROOT/'upstream/runtime/runtime/src/at1_system_menu.cpp').exists())


if __name__ == "__main__":
    unittest.main()
