// CPU only: production canonical store + presentation consumer. No game/window/input.
#include "at1_player_settings.hpp"
#include "presentation.hpp"
#include "settings.hpp"
#include "quickmenu.hpp"
#ifdef SETTINGS_NATIVE_FONT
#include "at1_font_raster.hpp"
#include <map>
#endif
#include <fstream>
#include <cassert>
#include <iostream>
int main(int argc,char **argv){
    assert(argc>=2);namespace s=at1_player_settings;
    const auto path=std::filesystem::path(argv[1])/"player-settings.ini";
    const s::Settings initial{{"language","ru-opening"},{"no_limit","0"},{"music_pack","music 日本/pack.txt"}};
    s::atomic_ini(path,initial);auto expected=s::read_player(path);assert(expected==initial);
    s::Video v;v.fps=144;
    // Same real output boundary used by the host, distinct from EE/audio pacing.
    host_presentation::boundary.configure(v.fps);
    const auto zero=host_presentation::Clock::time_point{};
    assert(host_presentation::boundary.begin(zero));
    assert(!host_presentation::boundary.begin(zero+std::chrono::milliseconds(5)));
    auto persisted=s::save_video(path,expected,v);const auto boot=s::read_player(path);
    assert(boot==persisted&&boot.at("fps_limit")=="144"&&boot.at("language")=="ru-opening"&&boot.at("no_limit")=="0");
    int fps=0;assert(host_presentation::parse_limit(boot.at("fps_limit").c_str(),fps)&&fps==144);
    bool refused=false;try{s::save_video(path,expected,v);}catch(const std::exception&){refused=true;}assert(refused);
    assert(s::read_player(path)==persisted);
    host_settings::Session session;session.path=path;session.current=v;session.edit();
    int calls=0;auto actual=v;
    const auto setter=[&](const s::Video &target,std::string &){
        ++calls;actual.width=target.width;actual.height=target.height;actual.fullscreen=target.fullscreen;
        actual.fps=target.fps;actual.cursor=target.cursor;actual.render_percent=target.render_percent;
        host_presentation::boundary.configure(target.fps);return true;
    };
    session.draft.fps=30;session.cancel(setter);assert(calls==0&&session.draft.fps==144);
    session.draft.fps=30;session.draft.width=1280;session.draft.height=800;session.draft.fullscreen=true;session.draft.cursor=200;session.draft.render_percent=200;
    assert(session.apply(100,setter)&&session.preview&&actual.fps==30&&actual.cursor==200&&actual.fullscreen);
    assert(s::read_player(path)==persisted&&actual.render_percent==200); // preview changes live state, not the INI
    assert(session.cancel(setter)&&actual.fps==144&&actual.cursor==0&&!actual.fullscreen&&actual.render_percent==100);
    session.draft.fps=60;assert(session.apply(0xfffffff0u,setter));
    assert(!session.tick(100,true,setter)); // SDL tick wrap must not expire immediately
    assert(session.tick(15000,true,setter)&&!session.preview&&actual.fps==144);
    session.draft.cursor=150;assert(session.apply(200,setter));
    assert(session.tick(201,false,setter)&&!session.preview&&actual.cursor==0);
    session.draft.fps=120;session.draft.width=1600;session.draft.render_percent=150;
    assert(session.apply(300,setter));assert(session.apply(301,setter)&&!session.preview);
    const auto next=s::read_player(path);assert(next.at("fps_limit")=="120"&&next.at("width")=="1600"&&next.at("render_percent")=="150");
    assert(next.at("profile")=="custom"&&next.at("height")=="1080"); // one-axis edit persists the complete resolution
    assert(next.at("no_limit")=="0"&&next.at("language")=="ru-opening"&&next.at("music_pack")=="music 日本/pack.txt");
    auto concurrent=next;concurrent["cursor_scale"]="200";s::atomic_ini(path,concurrent);
    session.draft.fps=30;assert(session.apply(400,setter));assert(!session.apply(401,setter));
    assert(!session.preview&&actual.fps==120&&s::read_player(path)==concurrent);
    session.edit();session.draft.fps=60;
    assert(!session.apply(500,[](const s::Video&,std::string &error){error="unsupported host mode";return false;}));
    assert(session.preview&&session.recovery&&s::read_player(path)==concurrent);
    assert(session.cancel(setter)&&!session.preview);
    for(const std::string &bad:std::vector<std::string>{"[launcher]\nfps_limit=60\nFPS_LIMIT=144\n","[other]\nfps_limit=60\n",std::string("[launcher]\nmusic_pack=\xc0\x80\n")}){
        bool rejected=false;try{(void)s::parse(bad);}catch(const std::exception&){rejected=true;}assert(rejected);
    }
    {
        host_settings::Session modes;
        host_settings::Video live;
        assert(modes.sync_present_mode(live,2) && modes.boot.present_mode==2 && modes.current.present_mode==2);
        assert(!modes.sync_present_mode(live,2));
        modes.draft.present_mode=1; // unrelated unsaved FIFO edit
        assert(modes.sync_present_mode(live,0) && modes.draft.present_mode==1 && modes.current.present_mode==0);
        modes.path=path;
        const auto set_mode=[&](const auto &video,std::string &) { live=video;return true; };
        assert(modes.apply(0,set_mode) && modes.preview && live.present_mode==1);
        assert(modes.sync_present_mode(live,0) && modes.draft.present_mode==0);
        assert(modes.cancel(set_mode) && live.present_mode==0 && modes.boot.present_mode==2);
        modes.current.present_mode=1;
        modes.draft.present_mode=2;
        assert(modes.apply(1,set_mode) && modes.preview && live.present_mode==2);
        assert(modes.sync_present_mode(live,0) && modes.current.present_mode==1);
        assert(modes.cancel(set_mode) && live.present_mode==1 && modes.draft.present_mode==1);
    }
    quickmenu::Menu menu;quickmenu::Values values;quickmenu::Picture picture;

    // Settings are exercised above and through the native System host bridge.
    // The remaining developer menu reuses the bounded native controls painter.
    values.key_rows={{"Confirm","Enter"},{"Cancel","Esc"},{"Move","WASD"}};
    menu.open();menu.set_key_rows(int(values.key_rows.size()));
    menu.move(5);assert(menu.choose()==quickmenu::Command::change_keys&&menu.on_keys_page());
    menu.draw(1280,800,values,picture);
    assert(picture.width>0&&picture.width<=1280&&picture.height<=800);
#ifdef SETTINGS_NATIVE_FONT
    const auto write_image=[&](const char *name){
        std::ofstream image(std::filesystem::path(argv[1])/name,std::ios::binary);
        image<<"P6\n"<<picture.width<<' '<<picture.height<<"\n255\n";
        for(auto pixel:picture.rgba){const char rgb[]{char(pixel&255),char((pixel>>8)&255),char((pixel>>16)&255)};image.write(rgb,3);}
        assert(image.good());
    };
    assert(argc==3);
    ps2::at1_text::NativeFontConfig font;font.file=argv[2];font.face="Rounded Mplus 1c Medium";font.weight=500;font.em=20;font.baseline=19;
    static std::map<char32_t,at1::native_ui::Glyph> glyphs;
    for (char32_t ch=32; ch<=U'ё'; ++ch) {
        if (ch>126 && ch!=U'Ё' && ch!=U'ё' && (ch<U'А' || ch>U'я')) continue;
        auto &glyph=glyphs[ch];
        std::string error;ps2::at1_text::NativeGlyphMetrics metrics;
        assert(ps2::at1_text::font_backend::rasterize(ch,font,glyph.alpha4,error,&metrics,1));
        glyph.advance=metrics.advance;
    }
    const auto glyph=[](char32_t ch) -> const at1::native_ui::Glyph * {
        const auto found=glyphs.find(ch);
        return found==glyphs.end()?nullptr:&found->second;
    };
    for (bool russian : {false,true}) {
        quickmenu::use_font(glyph, russian);
        menu.draw(1280,800,values,picture);
        write_image(russian ? "controls-panel-ru.ppm" : "controls-panel-en.ppm");
    }
#endif
    assert(menu.back()&&!menu.on_keys_page());
    menu.move(1);assert(menu.choose()==quickmenu::Command::none&&menu.quit_armed());
    menu.close();menu.open();assert(menu.choose()==quickmenu::Command::resume);
    std::cout<<"canonical store + preview/cancel/focus/timeout/next boot + real presentation consumer + native controls transitions PASS\n";
}
