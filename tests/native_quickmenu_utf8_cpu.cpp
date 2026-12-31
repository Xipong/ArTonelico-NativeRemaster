#include "../upstream/runtime/host/quickmenu.cpp"
#include <cassert>
#include <iostream>
int main() {
    using namespace quickmenu;
    const std::string broken=std::string("\xe2(\xa1")+"ABCЯ";
    const auto unicode=[](std::string_view text) { std::u32string out;visit_text(text,[&](char32_t ch){out+=ch;});return out; };
    assert(unicode(broken)==U"?(?ABCЯ");
    assert(unicode("\xc2!")==U"?!");
    assert(unicode(std::string("\xe2")+"Ж")==U"?Ж");
    for(int configured=0;configured<2;++configured) {
        use_font([](char32_t ch) -> const at1::native_ui::Glyph * {
            static const auto ascii=[] { at1::native_ui::Glyph g;g.advance=9;g.alpha4.fill(255);return g; }();
            static const auto russian=[] { auto g=ascii;g.advance=15;return g; }();
            return ch < 128 ? &ascii : ch <= U'ё' ? &russian : nullptr;
        }, configured != 0);
        const auto notice=player_text("Saved (F5)","Игра сохранена (F5)");
        assert(notice==(configured ? "Игра сохранена (F5)" : "Saved (F5)"));
        assert(player_text("Report complete",{})=="Report complete");
        Picture result;
        draw_note(800,480,std::string(notice),result);
        assert(!result.rgba.empty() && result.height==(configured ? 68 : 36));
        const auto normalized=::ps2::utf8::sanitize(broken);
        assert(ui_width(broken)==ui_width(normalized));
        Picture malformed,sanitized;
        draw_note(1280,720,broken,malformed);
        draw_note(1280,720,normalized,sanitized);
        assert(!malformed.rgba.empty() && malformed.rgba==sanitized.rgba);
    }
    const auto fits=[](const Picture &p,int w,int h) {
        return p.width>0 && p.height>0 && p.x>=0 && p.y>=0 &&
            p.width+p.x<=w && p.height+p.y<=h &&
            p.rgba.size()==std::size_t(p.width)*p.height;
    };
    const auto empty=[](const Picture &p) {return !p.width && !p.height && p.rgba.empty();};
    Picture ui;
    for(auto size:{std::pair{0,0},std::pair{25,720},std::pair{1000,10}}) {
        draw_note(size.first,size.second,"Saved",ui);
        assert(empty(ui));
    }
    draw_note(800,480,"Saved",ui);
    assert(fits(ui,800,480));
    Picture cyrillic,unknown;
    draw_note(800,480,"Ж",cyrillic);
    draw_note(800,480,"😀",unknown);
    assert(fits(cyrillic,800,480) && fits(unknown,800,480));
    assert(cyrillic.width!=unknown.width || cyrillic.rgba!=unknown.rgba);
    assert(find_glyph(U'😀') == find_glyph(U'?'));
    assert(find_glyph(U'Ж') != find_glyph(U'?'));
    // A long path must not make a failed F5 invisible in fullscreen.
    const auto detail = std::string("Could not save: no folder ") + std::string(240,'x');
    draw_note(640,480,detail,ui);
    assert(fits(ui,640,480) && std::find(ui.rgba.begin(),ui.rgba.end(),kTitle)!=ui.rgba.end());
    // At 80px there is room for Ж and three dots but not a second Ж.
    Picture expected;
    draw_note(80,240,"Could not load ЖЖЖ.state: cannot read the file",ui);
    draw_note(80,240,"Could not load Ж...",expected);
    assert(fits(ui,80,240) && ui.rgba==expected.rgba);
    draw_note(80,10,detail,ui);
    assert(empty(ui));
    std::cout<<"PASS native notifications: malformed UTF-8 recovery, exact fitted boundaries, bilingual text\n";
}
