from pathlib import Path
import subprocess

ROOT=Path(__file__).resolve().parents[1]


def test_settings_long_unicode_and_scrolled_mouse_mapping(tmp_path):
    source=tmp_path/'settings-layout.cpp'
    source.write_text(r'''
#include "quickmenu.cpp"
#include <cassert>
int main(){
    using namespace quickmenu;
    Values values;values.preview=true;values.preview_seconds=12;
    values.settings_note="Not saved: ";
    for(int i=0;i<80;++i)values.settings_note+="Очень длинный путь/";
    values.video.widescreen=true;values.video.render_percent=200;values.video.scale=0;
    values.aspect_pending=true;values.render_pending=true;
    const Command commands[]{Command::resolution,Command::fullscreen,Command::fps,Command::cursor,Command::aspect,Command::render_percent,Command::apply,Command::cancel};
    for(bool native:{false,true}){
        configure_font([&](char32_t ch,Glyph &glyph){glyph.advance=ch<128?12:24;glyph.tile.fill(255);return native;});
        for(auto size:{std::pair{320,240},{640,480},{1280,800},{1920,1080},{2560,1440}}){
            Menu menu;menu.open(true);menu.move(1);assert(menu.choose()==Command::settings);
            Picture picture;
            for(int selected=0;selected<int(std::size(commands));++selected){
                if(selected)menu.move(1);
                menu.draw(size.first,size.second,values,picture);
                assert(picture.width>0&&picture.height>0&&picture.x>=0&&picture.y>=0);
                assert(picture.x+picture.width<=size.first&&picture.y+picture.height<=size.second);
                bool found=false;int last_hit=-1;
                for(int y=picture.y;y<picture.y+picture.height;++y){
                    auto probe=menu;
                    if(!probe.select_at(picture.x+picture.width/2,y))continue;
                    last_hit=y;const auto action=probe.choose();
                    assert(std::find(std::begin(commands),std::end(commands),action)!=std::end(commands));
                    found|=action==commands[selected];
                }
                assert(found&&last_hit>=0);
                // The clipped status/hint area must not impersonate one of the
                // offscreen source rows (especially Apply or Cancel).
                for(int y=last_hit+1;y<picture.y+picture.height;++y){
                    auto probe=menu;assert(!probe.select_at(picture.x+picture.width/2,y));
                }
            }
            menu.draw(0,0,values,picture);assert(picture.rgba.empty()&&!menu.select_at(10,10));
            menu.draw(size.first,size.second,values,picture);assert(!picture.rgba.empty());
            menu.close();assert(!menu.select_at(picture.x+picture.width/2,picture.y+60));
            menu.open(true);assert(!menu.select_at(picture.x+picture.width/2,picture.y+60));
            menu.draw(size.first,size.second,values,picture);
            assert(menu.choose()==Command::resume); // no inherited scroll/selection
            menu.move(2);assert(menu.choose()==Command::change_keys&&menu.public_controls());
        }
    }
}
''')
    exe=tmp_path/'settings-layout'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'upstream/runtime/host'),
                    str(source),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
