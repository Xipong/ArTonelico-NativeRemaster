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
        Menu::draw_note(800,480,std::string(notice),result);
        assert(!result.rgba.empty() && result.height==(configured ? 68 : 36));
        const auto normalized=at1::utf8::sanitize(broken);
        assert(ui_width(broken)==ui_width(normalized));
        assert(fit_control_text(broken,ui_width(broken)+24)==normalized);
        const std::string mixed="Назначение 日本語 😀 abc";
        for(const auto &text:std::vector<std::string>{broken,mixed,"\xed\xa0\x80"}) {
            for(int width:{std::numeric_limits<int>::min(),-1,0,24,36,60,90,120,200,1000}) {
                const auto fitted=fit_control_text(text,width);
                assert(at1::utf8::valid(fitted));
                assert(fitted.empty() || ui_width(fitted)+24<=width);
                if(width>=ui_width(text)+24)assert(fitted==at1::utf8::sanitize(text));
            }
        }
        Values values;values.key_note=broken;
        values.key_rows.push_back({"Действие",mixed});
        Menu menu;menu.open();menu.move(6);assert(menu.choose()==Command::change_keys);
        for(auto size:{std::pair{320,240},std::pair{1280,720}}) {
            Picture picture;menu.draw(size.first,size.second,values,picture);
            assert(picture.width>0 && picture.height>0 && !picture.rgba.empty());
            assert(picture.x>=0 && picture.y>=0 && picture.x+picture.width<=size.first && picture.y+picture.height<=size.second);
        }
    }
    const auto fits=[](const Picture &p,int w,int h) {
        return p.width>0 && p.height>0 && p.x>=0 && p.y>=0 &&
            p.width+p.x<=w && p.height+p.y<=h &&
            p.rgba.size()==std::size_t(p.width)*p.height;
    };
    const auto empty=[](const Picture &p) {return !p.width && !p.height && p.rgba.empty();};
    Menu menu; menu.open();
    Values values; Picture ui;
    values.key_rows.push_back({"Action","Key"});
    for(bool keys:{false,true}) {
        if(keys) {
            menu.open();menu.move(6);
            assert(menu.choose()==Command::change_keys);
        }
        menu.draw(1280,720,values,ui);
        assert(fits(ui,1280,720));
        for(auto size:{std::pair{0,0},std::pair{1,1},std::pair{1280,10},
                       std::pair{25,720},std::pair{-1,720}}) {
            menu.draw(size.first,size.second,values,ui);
            assert(empty(ui));
            assert(!menu.select_at(640,360) && !menu.select_at(0,0));
        }
        menu.draw(1280,720,values,ui);
        assert(fits(ui,1280,720));
        const int x=ui.x+ui.width/2;
        bool clickable=false;
        for(int y=ui.y;y<ui.y+ui.height && !clickable;++y) clickable=menu.select_at(x,y);
        assert(clickable);
    }
    for(auto size:{std::pair{0,0},std::pair{25,720},std::pair{1000,10}}) {
        Menu::draw_note(size.first,size.second,"Saved",ui);
        assert(empty(ui));
    }
    Menu::draw_note(800,480,"Saved",ui);
    assert(fits(ui,800,480));
    assert(entry_text(1,values,false,true)=="Быстрое сохранение");
    Menu compact;compact.open();
    compact.draw(500,240,values,ui);
    assert(fits(ui,500,240));
    const auto compact_russian = ui.rgba;
    use_font(g_font, false);
    compact.draw(500,240,values,ui);
    assert(fits(ui,500,240) && ui.rgba != compact_russian);
    use_font(g_font, true);
    Picture cyrillic,unknown;
    Menu::draw_note(800,480,"Ж",cyrillic);
    Menu::draw_note(800,480,"😀",unknown);
    assert(fits(cyrillic,800,480) && fits(unknown,800,480));
    assert(cyrillic.width!=unknown.width || cyrillic.rgba!=unknown.rgba);
    use_font(nullptr, false);
    Menu::draw_note(800,480,"Ж",cyrillic);
    Menu::draw_note(800,480,"?",unknown);
    assert(cyrillic.rgba==unknown.rgba);
    std::cout<<"PASS actual native quickmenu: malformed UTF-8 recovery, exact fitted boundaries, bilingual controls page\n";
}
