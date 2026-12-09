from pathlib import Path
import subprocess

ROOT=Path(__file__).resolve().parents[2]


def test_debug_controls_layout_in_both_languages(tmp_path):
    source=tmp_path/'layout.cpp'
    source.write_text(r'''
#include "quickmenu.cpp"
#include <cassert>
int main(){
    using namespace quickmenu;
    Values values;values.confirm_key="Enter";
    values.key_note="Not saved: keys.ini changed; reopen PC menu to reload. Session only.";
    for(int i=0;i<24;++i)values.key_rows.push_back({"Right stick / direction "+std::to_string(i),"Right Shift, Right Control, Mouse wheel up, Keypad Enter"});
    for(int language=0;language<2;++language){
        use_font([](char32_t ch) -> const at1::native_ui::Glyph * {
            static const auto ascii=[] { at1::native_ui::Glyph g;g.advance=12;g.alpha4.fill(255);return g; }();
            static const auto russian=[] { auto g=ascii;g.advance=24;return g; }();
            return ch < 128 ? &ascii : &russian;
        }, language != 0);
        assert(std::string(ui("Управление","Controls"))==(language?"Управление":"Controls"));
        const std::string long_utf8="Длинное назначение клавиши мыши и клавиатуры";
        for(int width:{0,12,24,40,100,240,700}){
            const auto fitted=fit_control_text(long_utf8,width);
            assert(at1::utf8::valid(fitted));
            assert(fitted.empty()||ui_width(fitted)+24<=width);
        }
        for(auto size:{std::pair{320,240},{640,480},{1280,720},{1280,800},{1920,1080},{2560,1440}}){
            Menu menu;menu.open();
            Picture picture;menu.draw(size.first,size.second,values,picture);
            assert(!picture.rgba.empty());
            assert(picture.x+picture.width<=size.first&&picture.y+picture.height<=size.second);
            Menu::draw_note(size.first,size.second,language ? "Сохранено" : "Saved",picture);
            assert(!picture.rgba.empty());
            assert(picture.x+picture.width<=size.first&&picture.y+picture.height<=size.second);
            menu.move(6);assert(menu.choose()==Command::change_keys);
            menu.draw(size.first,size.second,values,picture);
            assert(picture.width>0&&picture.height>0&&picture.x>=0&&picture.y>=0);
            assert(picture.x+picture.width<=size.first&&picture.y+picture.height<=size.second);
            assert(picture.rgba.size()==std::size_t(picture.width)*picture.height);
            assert(std::any_of(picture.rgba.begin(),picture.rgba.end(),[](auto p){return p!=kPanel&&p!=kFrame;}));
            // Every source binding remains reachable and correctly hit-tested
            // after the responsive visible-row count scrolls it into view.
            for(int row=0;row<24;++row){
                if(row)menu.move(1);
                menu.draw(size.first,size.second,values,picture);
                bool found=false;
                for(int y=picture.y;y<picture.y+picture.height;++y){
                    auto probe=menu;
                    if(probe.select_at(picture.x+picture.width/2,y)&&probe.choose()==Command::key_edit&&probe.key_row()==row){found=true;break;}
                }
                assert(found);
            }
            bool save=false,back=false;
            for(int y=picture.y;y<picture.y+picture.height;++y){
                auto probe=menu;
                if(!probe.select_at(picture.x+picture.width/2,y))continue;
                const auto command=probe.choose();
                save|=command==Command::key_save;
                back|=!probe.on_keys_page();
            }
            assert(save&&back);
            menu.draw(0,0,values,picture);assert(picture.rgba.empty()&&!menu.select_at(1,1));
            menu.draw(size.first,size.second,values,picture);assert(!picture.rgba.empty());
        }
    }

}
''')
    exe=tmp_path/'layout'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'upstream/runtime/host'),
                    '-I'+str(ROOT/'native'),str(source),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
