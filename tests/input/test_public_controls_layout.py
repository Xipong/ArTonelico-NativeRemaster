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
    // The F5/F8 refusal has 12 ASCII and 36 Cyrillic glyphs. Odd advances
    // make rounding once per glyph observably different from scaling the line.
    use_font([](char32_t ch) -> const at1::native_ui::Glyph * {
        static const auto ascii=[] { at1::native_ui::Glyph g;g.advance=9;g.alpha4.fill(255);return g; }();
        static const auto russian=[] { auto g=ascii;g.advance=15;return g; }();
        return ch < 128 ? &ascii : &russian;
    }, true);
    const auto unavailable=player_text("F5/F8 unavailable. Use in-game saves.",
                                       "F5/F8 недоступны. Используйте сохранения в игре.");
    Picture note;
    for(int w:{1280,682,681,370,369,320,234}) {
        draw_note(w,240,unavailable,note);
        assert(note.width==(w>=682 ? 682 : w>=370 ? 370 : 234));
        assert(note.height==(w>=682 ? 34 : w>=370 ? 22 : 18));
        assert(note.x>=0 && note.x+note.width<=w && note.y>=0 && note.y+note.height<=240);
        assert(std::find(note.rgba.begin(),note.rgba.end(),kTitle)!=note.rgba.end());
    }
    draw_note(233,240,unavailable,note);
    assert(!note.width && !note.height && note.rgba.empty());
}
''')
    exe=tmp_path/'layout'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'upstream/runtime/host'), '-I'+str(ROOT/'upstream/runtime/core/host'),
                    '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/core/runtime/include'),str(source),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
