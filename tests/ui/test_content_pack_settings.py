"""Content pack settings use the existing native menu and restart transaction."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class ContentPackSettings(unittest.TestCase):
    def test_native_page_routes_and_preserves_transaction(self):
        compiler = os.environ.get("CXX") or shutil.which("c++")
        if not compiler:
            self.skipTest("C++20 compiler unavailable")
        source = r'''
#include "at1_system_menu.hpp"
#include "at1_pc_settings_model.hpp"
#include "settings.hpp"
#include <cassert>
#include <filesystem>
int main(int argc, char **argv) {
    namespace menu=ps2::at1_system_menu;
    namespace ui=at1::pc_settings;
    using C=menu::Command;
    assert(argc==2);
    for (C command : {C::begin,C::apply,C::cancel,C::key_save,C::finish,C::clear_music})
        assert(!menu::adjustment_command(command));
    for (C command : {C::fps,C::resolution,C::aspect,C::language,C::background_audio,C::wall_textures})
        assert(menu::adjustment_command(command));
    menu::HostView view;
    view.unchanged=true;
    const auto root=ui::layout(view);
    assert(root.count==5 && root.actions[4]==C::cancel);
    view.packs_available=true;
    const auto with_packs=ui::layout(view);
    assert(with_packs.count==6 && with_packs.actions[4]==C::packs);
    view.section=ps2::at1_system_menu::Section::packs;view.texture_pack_pending=true;
    const auto commands=ui::layout(view);
    assert(commands.count==5 && commands.actions[0]==C::choose_textures && commands.actions[1]==C::clear_textures);
    assert(commands.actions[2]==C::choose_music && commands.actions[3]==C::clear_music && commands.actions[4]==C::packs_back);
    assert(menu::navigation_command(commands.actions[4]));
    view.walls_available=true;
    const auto with_walls=ui::layout(view);
    assert(with_walls.count==6 && with_walls.actions[4]==C::wall_textures && with_walls.actions[5]==C::packs_back);
    view.walls_available=false;
    const auto page=ui::build(view,0);
    assert(page.rows[0]==U"> Выбрать текстуры... *");
    assert(page.rows[1]==U"  Исходные текстуры");
    assert(page.rows[2]==U"  Выбрать музыку...");
    assert(page.rows[4]==U"  Назад");
    assert(page.note==U"Текстуры: после перезапуска");
    std::u32string ru;
    assert(ui::russian_line(1,page,ru) && ru.ends_with(U" *"));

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
    assert(session.note.code==at1::settings::StatusCode::saved_restart);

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
    assert(session.apply(201,setter));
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
                            "-I"+str(ROOT/"native"),"-I"+str(ROOT/"upstream/runtime/host"), "-I"+str(ROOT/"upstream/runtime/core/host"),
                            "-I"+str(ROOT/"upstream/runtime/runtime/include"), "-I"+str(ROOT/"upstream/runtime/core/runtime/include"),
                            str(cpp),"-o",str(exe)],check=True,timeout=60)
            subprocess.run([str(exe),tmp],check=True,timeout=30)

if __name__ == "__main__":
    unittest.main()
