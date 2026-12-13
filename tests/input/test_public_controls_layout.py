from pathlib import Path
import subprocess

ROOT=Path(__file__).resolve().parents[2]


def test_save_notice_layout_in_both_languages(tmp_path):
    source=tmp_path/'layout.cpp'
    source.write_text(r'''
#include "quickmenu.cpp"
#include <cassert>
int main(){
    using namespace quickmenu;
    for(int language=0;language<2;++language){
        use_font([](char32_t ch) -> const at1::native_ui::Glyph * {
            static const auto ascii=[] { at1::native_ui::Glyph g;g.advance=12;g.alpha4.fill(255);return g; }();
            static const auto russian=[] { auto g=ascii;g.advance=24;return g; }();
            return ch < 128 ? &ascii : &russian;
        }, language != 0);
        for(auto size:{std::pair{320,240},{640,480},{1280,720},{1280,800},{1920,1080},{2560,1440}}){
            Picture picture;
            const auto text=player_text("Saved","Сохранено");
            draw_note(size.first,size.second,text,picture);
            assert(picture.width>0&&picture.height>0&&picture.x>=0&&picture.y>=0);
            assert(picture.x+picture.width<=size.first&&picture.y+picture.height<=size.second);
            assert(picture.rgba.size()==std::size_t(picture.width)*picture.height);
            assert(std::any_of(picture.rgba.begin(),picture.rgba.end(),[](auto p){return p!=kPanel&&p!=kFrame;}));
            draw_note(0,0,text,picture);
            assert(picture.rgba.empty());
            draw_note(size.first,size.second,text,picture);
            assert(!picture.rgba.empty());
        }
    }

}
''')
    exe=tmp_path/'layout'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'upstream/runtime/host'),
                    '-I'+str(ROOT/'native'),str(source),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
