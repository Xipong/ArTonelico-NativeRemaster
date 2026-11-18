from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def test_recovery_labels_and_real_menu(tmp_path):
    source = tmp_path / 'quick.cpp'
    source.write_text(r'''
#include "quickmenu.cpp"
#include <cassert>
int main(){
    quickmenu::Values v;
    assert(quickmenu::settings_action_label(v)=="Apply and preview");
    v.confirm_key="Space";v.unchanged=true;
    assert(quickmenu::settings_action_label(v)=="No changes to save");
    assert(quickmenu::settings_action_hint(v)=="Edit a setting first.");
    v.unchanged=false;v.save_for_restart=true;
    assert(quickmenu::settings_action_label(v)=="Save for restart");
    assert(quickmenu::settings_action_hint(v)=="Space: save for next launch. Esc: cancel.");
    v.preview=true;v.preview_seconds=12;
    assert(quickmenu::settings_action_label(v)=="Keep changes (12 s)");
    v.recovery=true;v.confirm_key="Space";
    assert(quickmenu::settings_action_label(v)=="Retry restore");
    assert(quickmenu::settings_action_hint(v)=="Space: retry restore; Esc: retry cancel.");
    quickmenu::Menu menu;menu.open(true);menu.move(1);
    assert(menu.choose()==quickmenu::Command::settings&&menu.on_settings_page());
    quickmenu::Picture picture;
    menu.draw(1920,1080,v,picture);
    assert(!picture.rgba.empty());
    menu.move(6);assert(menu.choose()==quickmenu::Command::apply);
    menu.move(1);assert(menu.choose()==quickmenu::Command::cancel);
    // No countdown or Save wording in recovery, even if stale seconds remain.
    v.preview_seconds=15;assert(quickmenu::settings_action_label(v)=="Retry restore");
    quickmenu::configure_font([](char32_t,quickmenu::Glyph&){return true;});
    assert(quickmenu::settings_action_label(v)=="Повторить восстановление");
    menu.draw(1920,1080,v,picture);assert(!picture.rgba.empty());
    v.preview=v.recovery=false;
    assert(quickmenu::settings_action_label(v)=="Сохранить для перезапуска");
}
''')
    exe = tmp_path / 'quick'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror',
                    '-fsanitize=undefined','-fno-sanitize-recover=all',
                    '-I'+str(ROOT/'upstream/runtime/host'),str(source),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
    host=(ROOT/'upstream/runtime/host/window.cpp').read_text()
    assert 'v.recovery=g_settings.recovery;' in host
