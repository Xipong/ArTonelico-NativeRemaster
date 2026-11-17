#include "../upstream/runtime/host/quickmenu.cpp"
#include <cassert>
#include <iostream>
int main() {
    using namespace quickmenu;
    const std::string broken=std::string("\xe2(\xa1")+"ABCЯ";
    assert(unicode(broken)==U"?(?ABCЯ");
    assert(unicode("\xc2!")==U"?!");
    assert(unicode(std::string("\xe2")+"Ж")==U"?Ж");
    for(int configured=0;configured<2;++configured) {
        if(configured)assert(configure_font([](char32_t c,Glyph &g){g.advance=c<128?9:15;g.tile.fill(255);return true;}));
        else assert(!configure_font([](char32_t,Glyph&){return false;}));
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
        Menu menu;menu.open(true);menu.move(2);assert(menu.choose()==Command::change_keys);
        for(auto size:{std::pair{320,240},std::pair{1280,720}}) {
            Picture picture;menu.draw(size.first,size.second,values,picture);
            assert(picture.width>0 && picture.height>0 && !picture.rgba.empty());
            assert(picture.x>=0 && picture.y>=0 && picture.x+picture.width<=size.first && picture.y+picture.height<=size.second);
        }
    }
    std::cout<<"PASS actual native quickmenu: malformed UTF-8 recovery, exact fitted boundaries, bilingual controls page\n";
}
