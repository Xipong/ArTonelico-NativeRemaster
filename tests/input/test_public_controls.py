from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def test_debug_controls_parent_and_capture_lifecycle(tmp_path):
    source=tmp_path/'controls.cpp'
    source.write_text(r'''
#include "quickmenu.hpp"
#include <cassert>
int main(){
    using quickmenu::Command;
    quickmenu::Values values;
    values.key_rows={{"Confirm","Enter"},{"Cancel","Backspace"},{"Move","WASD"}};
    quickmenu::Menu menu;quickmenu::Picture picture;
    menu.open();menu.set_key_rows(3);menu.draw(1920,1080,values,picture);
    // Discover the actual rendered mouse hit region instead of assuming scale.
    int control_y=-1;
    for(int y=picture.y;y<picture.y+picture.height;++y){
        auto probe=menu;
        if(probe.select_at(picture.x+picture.width/2,y)&&probe.choose()==Command::change_keys){control_y=y;break;}
    }
    assert(control_y>=0&&menu.select_at(picture.x+picture.width/2,control_y));
    assert(menu.choose()==Command::change_keys&&menu.on_keys_page());
    menu.draw(1920,1080,values,picture);
    assert(menu.choose()==Command::key_edit&&menu.capturing());
    assert(!menu.select_at(picture.x+picture.width/2,picture.y+60)); // capture owns input
    menu.stop_capture();menu.move(3);
    assert(menu.choose()==Command::none); // Defaults still asks twice.
    assert(menu.choose()==Command::key_defaults);
    menu.move(1);assert(menu.choose()==Command::key_save&&menu.on_keys_page());
    menu.move(1);assert(menu.choose()==Command::none&&!menu.on_keys_page());
    assert(!menu.capturing());
    assert(menu.choose()==Command::change_keys); // highlight returns to Controls
    assert(menu.back()&&!menu.on_keys_page());
    menu.move(1);assert(menu.choose()==Command::none&&menu.quit_armed());
    menu.move(-1);assert(!menu.quit_armed()&&menu.choose()==Command::change_keys);
    menu.choose();assert(menu.capturing());menu.close();menu.open();
    assert(!menu.capturing()&&menu.choose()==Command::resume);
    // Reopening returns to the one debug root, with no stale capture.
    menu.open();menu.move(3);assert(menu.side()==Command::look);
    menu.move(1);assert(menu.side()==Command::none&&menu.choose()==Command::keys);
    menu.move(1);assert(menu.choose()==Command::change_keys);
    assert(menu.back()&&!menu.on_keys_page());
    assert(menu.choose()==Command::change_keys);
}
''')
    exe=tmp_path/'controls'
    host=ROOT/'upstream/runtime/host'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                    '-I'+str(host),'-I'+str(ROOT/'native'),str(source),str(host/'quickmenu.cpp'),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
