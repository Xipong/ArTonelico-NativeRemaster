#include "../native/at1_pc_settings_model.hpp"
#include <cassert>
#include <climits>
#include <iostream>
#include <type_traits>
namespace model=at1::pc_settings;
void fits(const model::View &view) {
    for(unsigned selected=0;selected<model::row_count;++selected) {
        const auto page=model::build(view,selected);
        for(unsigned i=0;i<model::row_count;++i) {
            assert(page.rows[i].size()<=model::source_line_glyphs);
            for(const auto c:page.rows[i])assert(c>=32&&c<127);
            assert(page.rows[i][0]==(selected==i?'>':' '));
            std::u32string ru;assert(model::russian_line(i+1,page.rows[i],ru));
            assert(ru.size()<=model::source_line_glyphs);
            // Existing caption/native font paths support ASCII and Cyrillic;
            // new labels must not add an unprovided punctuation/glyph bank.
            for(const auto c:ru)assert((c>=32&&c<127)||(c>=0x400&&c<=0x45f));
        }
        assert(!page.note.empty()&&page.note.size()<=model::source_line_glyphs);
        std::u32string ru;assert(model::russian_line(8,page.note,ru));
        assert(ru.size()<=model::source_line_glyphs);
        assert(ru!=std::u32string(page.note.begin(),page.note.end()));
    }
}
int main() {
    static_assert(std::is_same_v<model::View,ps2::at1_system_menu::HostView>);
    model::View view;view.width=1280;view.height=720;
    auto page=model::build(view,2);
    const std::array<std::string,7> basic{{"  Resolution: 1280 x 720","  Fullscreen: OFF","> Present cap: 60 FPS",
        "  Game & display settings","  Audio settings","  Preview for 15 s","  Back / cancel"}};
    assert(page.rows==basic && page.note=="Output cap; game speed fixed");
    view.fps=0;page=model::build(view,2);
    assert(page.rows[2]=="> Present cap: Unlimited" && page.note=="No cap; game speed unchanged");
    view.advanced=true;view.cursor=0;view.present_mode=4;
    page=model::build(view,3);
    const std::array<std::string,7> advanced{{"  Cursor size: Auto","  Interpolation: OFF","  Mode: Relaxed",
        "> Queue: Auto","  Controls","  Preview for 15 s","  Back to display"}};
    assert(page.rows==advanced && page.note=="Auto: backend queue depth");
    std::u32string text_interpolation;
    assert(model::russian_line(2,advanced[1],text_interpolation) && text_interpolation==U"  Интерполяция: выкл.");
    auto motion=view;
    motion.interpolation_hz=240;
    page=model::build(motion,1);
    assert(page.rows[1]=="> Interpolation: 240 Hz" && page.note=="Where motion data is available");
    assert(model::russian_line(2,page.rows[1],text_interpolation) && text_interpolation==U"> Интерполяция: 240 Гц");
    assert(model::localized_line(2,page.rows[1],text_interpolation,nullptr,true) && text_interpolation==U"> 動き補間: 240 Hz");
    assert(model::localized_line(8,page.note,text_interpolation,nullptr,true) && text_interpolation==U"動きデータがある場面のみ");
    fits(motion);
    auto walls=view;
    walls.audio=true;walls.packs=true;walls.packs_available=true;walls.walls_available=true;
    page=model::build(walls,4);
    assert(page.rows[4]=="> Wall textures: Original" && page.note=="Wall textures: next launch");
    walls.next_installed_walls=true;walls.walls_pending=true;
    page=model::build(walls,4);
    assert(page.rows[4]=="> Wall textures: Installed *");
    std::u32string walls_ru;
    assert(model::russian_line(5,page.rows[4],walls_ru) && walls_ru==U"> Стены: установленные *");
    fits(walls);
    model::View sound;
    sound.audio=true;
    assert(model::build(sound,4).rows[4]=="> More audio settings");
    assert(model::build(sound,6).rows[6]=="> Back to basic");
    sound.audio_levels=true;
    assert(model::build(sound,6).rows[6]=="> Back to audio");
    assert(model::build(sound,1).rows[1]=="> Basic settings");
    assert(model::build(sound,4).rows[4]=="> Audio settings");
    sound.soundtrack_available=true;
    page=model::build(sound,1);
    assert(page.rows[1]=="> Soundtrack: Original"&&page.note=="Soundtrack: next launch");
    sound.next_installed_soundtrack=sound.soundtrack_pending=true;
    page=model::build(sound,1);
    assert(page.rows[1]=="> Soundtrack: Installed *");
    assert(model::russian_line(2,page.rows[1],walls_ru)&&walls_ru==U"> Музыка: установленная *");
    fits(sound);
    view.frame_latency=8;page=model::build(view,3);
    assert(page.rows[3]=="> Queue: 8 frames" && page.note=="Lower may reduce input delay");
    view.audio=true;view.audio_mode=1;view.audio_background=1;view.audio_output_default=false;
    view.next_widescreen=true;view.aspect_pending=true;view.render_percent=150;
    const auto display=model::build(view,1);
    assert(display.rows[4]=="  Basic settings" && display.rows[6]=="  Back to basic");
    assert(display.rows[0]=="  Aspect: Match window *");
    assert(display.rows[1]=="> Render: 150% (SS target)" && display.note=="Larger image, scaled down");
    auto low_render = view;
    low_render.render_percent = 75;
    assert(model::context_note(low_render,1)=="Smaller image, scaled up");
    low_render.render_percent = 100;
    assert(model::context_note(low_render,1)=="Matches the game view");
    std::u32string ru;
    view.language_managed=true;
    assert(model::build(view,3).rows[3]=="> Language: Japanese");
    assert(model::build(view,3).note=="Russian package unavailable");
    view.russian_available=true;view.next_russian=true;view.language_pending=true;
    const auto language=model::build(view,3);
    assert(language.rows[3]=="> Language: Russian opening *" && language.note=="Language: next launch");
    assert(model::russian_line(4,language.rows[3],ru) && ru==U"> Язык: русский пролог *");
    assert(model::russian_line(1,display.rows[0],ru) && ru==U"  Формат: по окну *");
    assert(model::russian_line(2,display.rows[1],ru) && ru==U"> Рендер: 150% (суперсэмпл.)");
    view.save_for_restart=true;page=model::build(view,5);
    assert(page.rows[5]=="> Save for restart" && page.note=="Applies on next launch");
    assert(model::russian_line(6,page.rows[5],ru) && ru==U"> Сохранить для перезапуска");
    assert(model::russian_line(8,page.note,ru) && ru==U"Применится при новом запуске");
    fits(view);
    view.save_for_restart=false;view.unchanged=true;page=model::build(view,5);
    assert(page.rows[5]=="> No changes to save" && page.note=="Edit a setting first");
    assert(model::russian_line(6,page.rows[5],ru) && ru==U"> Нет изменений");
    assert(model::russian_line(8,page.note,ru) && ru==U"Сначала измените настройку");
    fits(view);
    view.unchanged=false;
    view.advanced=false;
    std::snprintf(view.audio_output_name.data(),view.audio_output_name.size(),"USB headphones");
    page=model::build(view,0);
    assert(page.rows[0]=="> Basic settings" && page.rows[1]=="  Audio: Direct" && page.rows[2]=="  Background: Mute");
    assert(page.note=="Return to basic settings");
    assert(model::build(view,1).note=="Direct: no stretch, may gap");
    assert(model::russian_line(1,page.rows[0],ru) && ru==U"> Основные настройки");
    assert(model::build(view,3).note=="USB headphones");
    view.save_for_restart=true;view.preview=true;page=model::build(view,5);
    assert(page.rows[5]=="> Keep / save changes" && page.rows[6]=="  Cancel / restore");
    assert(page.note=="Keep saves; cancel restores");
    assert(model::build(view,6).note=="Restore previous settings");
    view.recovery=true;assert(model::build(view,5).rows[5]=="> Retry restore");
    assert(model::build(view,6).rows[6]=="> Back / retry restore");
    assert(model::build(view,6).note=="Retry restore; back on success");
    std::snprintf(view.note.data(),view.note.size(),"REVERT FAILED: error");
    assert(model::build(view,0).note=="REVERT FAILED: error");
    assert(model::build(view,0,true).note=="Waiting for host...");
    for(const auto &[host, expected] : std::array{
        std::pair{"Focus lost; previous settings restored.", U"Потеря фокуса: отменено"},
        std::pair{"Preview timed out; previous settings restored.", U"Время вышло: отменено"},
        std::pair{"Previous settings restored; edit again.", U"Прежние настройки возвращены"},
        std::pair{"Not saved: player settings changed externally; reopen the menu", U"Не сохранено. Откройте заново"}}) {
        std::snprintf(view.note.data(),view.note.size(),"%s",host);
        const auto note=model::build(view,5).note;
        assert(note.size()<=model::source_line_glyphs);
        assert(model::russian_line(8,note,ru) && ru==expected);
    }
    // The pure model also bounds externally supplied unterminated arrays.
    view.note.fill('x');assert(model::build(view,0).note.size()==view.note.size());
    std::u32string text;
    assert(model::russian_line(0,"PC SETTINGS",text) && text==U"Настройки ПК");
    assert(model::russian_line(3,basic[2],text) && text==U"> Лимит вывода: 60 FPS");
    assert(model::russian_line(3,"> Present cap: Unlimited",text) && text==U"> Лимит вывода: без лимита");
    assert(model::russian_line(4,"> Queue: 8 frames",text) && text==U"> Очередь: 8 кадр.");
    assert(model::russian_line(6,"> Retry restore",text) && text==U"> Повторить восстановление");
    assert(model::russian_line(8,"REVERT FAILED: error",text) && text==U"REVERT FAILED: error");
    assert(!model::russian_line(8,"Revert in 16 s: keep / cancel",text));
    assert(!model::russian_line(1,"Resolution: 1280 x 720",text));
    // Every newly authored setting value/help/action fits both source and
    // native glyph budgets; no clipped suffix is needed to interpret a row.
    view={};view.width=3840;view.height=2160;
    for(const auto fps:{0,60,165,INT_MAX}) {view.fps=fps;fits(view);}
    view.fullscreen=true;fits(view);
    view.advanced=true;
    for(int mode=0;mode<5;++mode)for(int queue=0;queue<=8;++queue) {
        view.present_mode=mode;view.frame_latency=queue;fits(view);
    }
    for(const auto cursor:{0,100,150,200}) {view.cursor=cursor;fits(view);}
    view.audio=true;
    for(bool wide:{false,true})for(bool pending:{false,true})for(const int percent:{50,75,100,125,150,200}){
        view.next_widescreen=wide;view.aspect_pending=pending;view.render_percent=percent;fits(view);
    }
    view.advanced=false;
    for(int audio=0;audio<=1;++audio)for(int background=0;background<=1;++background) {
        view.audio_mode=audio;view.audio_background=background;
        fits(view);
        view.audio_levels=true;fits(view);view.audio_levels=false;
    }
    view.preview=true;fits(view);view.recovery=true;fits(view);
    for(unsigned seconds=0;seconds<=15;++seconds) {
        std::snprintf(view.note.data(),view.note.size(),"Revert in %u s: keep / cancel",seconds);
        for(unsigned selected=0;selected<7;++selected) {
            const auto result=model::build(view,selected);
            assert(result.note==std::string_view(view.note.data()));
            assert(model::russian_line(8,result.note,text)&&text.size()<=model::source_line_glyphs);
            assert(model::build(view,selected,true).note=="Waiting for host...");
        }
    }
    std::cout<<"PASS independent PC settings model: values, context, status precedence and source/native glyph limits\n";
}
