#include "../native/at1_pc_settings_model.hpp"
#include <cassert>
#include <iostream>
#include <type_traits>
namespace model=at1::pc_settings;
int main() {
    static_assert(std::is_same_v<model::View,ps2::at1_system_menu::HostView>);
    model::View view;view.width=1280;view.height=720;
    auto page=model::build(view,2);
    const std::array<std::string,7> basic{{"  Resolution: 1280 x 720","  Fullscreen: OFF","> Present FPS: 60",
        "  More settings","  Audio settings","  Apply / preview","  Back / cancel"}};
    assert(page.rows==basic && page.note.empty());
    view.advanced=true;view.cursor=0;view.present_mode=4;
    page=model::build(view,3);
    const std::array<std::string,7> advanced{{"  Cursor: Auto","  Scale (restart): 1","  Mode (restart): Relaxed",
        "> Queue (restart): Auto","  Basic settings","  Apply / preview","  Back / cancel"}};
    assert(page.rows==advanced);
    view.audio=true;view.audio_mode=1;view.audio_background=1;view.audio_output_default=false;
    std::snprintf(view.audio_output_name.data(),view.audio_output_name.size(),"USB headphones");
    page=model::build(view,0);
    assert(page.rows[0]=="> Audio: Direct" && page.rows[1]=="  Background: Mute");
    assert(page.note=="Direct: no stretch, may gap");
    assert(model::build(view,3).note=="USB headphones");
    view.preview=true;assert(model::build(view,5).rows[5]=="> Keep changes");
    view.recovery=true;assert(model::build(view,5).rows[5]=="> Retry restore");
    std::snprintf(view.note.data(),view.note.size(),"REVERT FAILED: error");
    assert(model::build(view,0).note=="REVERT FAILED: error");
    assert(model::build(view,0,true).note=="Waiting for host...");
    // The pure model also bounds externally supplied unterminated arrays.
    view.note.fill('x');assert(model::build(view,0).note.size()==view.note.size());
    std::u32string text;
    assert(model::russian_line(0,"PC SETTINGS",text) && text==U"Настройки ПК");
    assert(model::russian_line(3,basic[2],text) && text==U"> Частота показа: 60");
    assert(model::russian_line(6,"> Retry restore",text) && text==U"> Повторить восстановление");
    assert(model::russian_line(8,"REVERT FAILED: error",text) && text==U"REVERT FAILED: error");
    assert(!model::russian_line(8,"Revert in 16 s: keep / cancel",text));
    assert(!model::russian_line(1,"Resolution: 1280 x 720",text));
    std::cout<<"PASS independent PC settings model: exact rows, modes, status precedence, language mapping\n";
}
