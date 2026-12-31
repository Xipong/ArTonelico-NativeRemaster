#include "fixtures/pc_settings_source_oracle.hpp"
#include <cassert>
#include <climits>
#include <iostream>
#include <type_traits>
namespace model=pc_settings_source_oracle;
void fits(const model::View &view) {
    const auto layout=model::layout(view);
    for(unsigned selected=0;selected<layout.count;++selected) {
        const auto page=model::build(view,selected);
        for(unsigned i=0;i<model::row_count;++i) {
            if(i>=layout.count){assert(page.rows[i].empty());continue;}
            assert(page.rows[i].size()<=model::source_line_glyphs);
            for(const auto c:page.rows[i])assert(c>=32&&c<127);
            assert(page.rows[i][0]==(selected==i?'>':' '));
            std::u32string ru;if(!model::russian_line(i+1,page,ru)){std::cerr << "untranslated row " << i << ": " << page.rows[i] << "\n";std::abort();}
            assert(ru.size()<=model::source_line_glyphs);
            // Existing caption/native font paths support ASCII and Cyrillic;
            // new labels must not add an unprovided punctuation/glyph bank.
            for(const auto c:ru)assert((c>=32&&c<127)||(c>=0x400&&c<=0x45f));
        }
        assert(!page.note.empty()&&page.note.size()<=model::source_line_glyphs);
        std::u32string ru;assert(model::russian_line(8,page,ru));
        assert(ru.size()<=model::source_line_glyphs);
        assert(ru!=std::u32string(page.note.begin(),page.note.end()));
    }
}
int main() {
    static_assert(std::is_same_v<model::View,ps2::at1_system_menu::HostView>);
    model::View view;view.width=1280;view.height=720;
    namespace pc=at1::pc_settings;
    {
        model::View controls;
        controls.section=pc::Section::controls;
        auto &rows=controls.key_rows;
        rows[0].action=12;rows[1].action=13;rows[2].action=15;rows[3].action=14;
        const char *names[]={"Left Ctrl, Right Ctrl, Backspace","Enter, Keypad Enter, Space, E, Middle Mouse",
                             "Keyboard Illumination Toggle","Right Ctrl"};
        for(unsigned i=0;i<rows.size();++i)
            std::snprintf(rows[i].keys.data(),rows[i].keys.size(),"%s",names[i]);
        for(bool jp:{false,true}) {
            controls.japanese=jp;
            const auto page=pc::build(controls,0);
            assert(page.rows[0]==(jp?U"> ジャンプ/戻る: Left Ctrl ...":U"> Прыжок/назад: Left Ctrl ..."));
            assert(page.rows[1]==(jp?U"  話す/決定: Enter ...":U"  Действие/ОК: Enter ..."));
            assert(page.rows[2]==(jp?U"  メニュー: ...":U"  Меню игры: ..."));
            assert(page.rows[3].ends_with(U": Right Ctrl"));
            for(unsigned i=0;i<rows.size();++i) {
                assert(page.rows[i].size()<=pc::source_line_glyphs);
                std::u32string english;
                assert(pc::caption(i+1,page,english,pc::Locale::source) && english.size()<=pc::source_line_glyphs);
                const auto shown=pc::key_details(pc::build(controls,i));
                assert(shown==(i==3?U"":pc::ascii(names[i])));
            }
            assert(pc::key_details(pc::build(controls,0,true)).empty());
            controls.key_capture=true;
            assert(pc::key_details(pc::build(controls,0)).empty());
            controls.key_capture=false;
            controls.note=at1::settings::StatusCode::binding_saved;
            assert(pc::key_details(pc::build(controls,0)).empty());
            assert(pc::key_details(pc::build(controls,1))==pc::ascii(names[1]));
            controls.note=at1::settings::StatusCode::binding_unsaved;
            assert(pc::key_details(pc::build(controls,1)).empty());
            controls.note.clear();
            controls.controls_parts=2;
            const auto part=pc::build(controls,4);
            assert(part.rows[4].ends_with(U"1 / 6 (1/2)"));
            controls.controls_part=1;
            assert(!pc::same_controls(part,pc::build(controls,4)));
            controls.controls_part=0;controls.controls_parts=1;
        }
        assert(pc::key_preview("Left Ctrl, Right Ctrl, Backspace, Keyboard Illumination Toggle, X",60)==
               "Left Ctrl, Right Ctrl, Backspace ...");
        assert(pc::key_preview("Right Ctrl",9)=="...");
        for(unsigned n=0;n<4;++n)assert(pc::key_preview("Right Ctrl",n)==std::string(n,'.'));
        const auto initial=pc::build(controls,0);
        std::snprintf(rows[0].keys.data(),rows[0].keys.size(),"Left Ctrl, Right Alt, Backspace");
        const auto changed=pc::build(controls,0);
        assert(initial.rows==changed.rows && !pc::same_controls(initial,changed));
    }
    const auto title_options=pc::build(view,6,false,true);
    assert(!title_options.exit_available && title_options.exit.empty());
    const auto system=pc::build(view,7,false,true,nullptr,true);
    assert(system.exit==U"  Выйти на рабочий стол" && !system.exit_armed);
    const auto armed=pc::build(view,7,false,true,nullptr,true,true);
    assert(armed.exit==U"  Выйти без сохранения?" && !pc::same_controls(system,armed));
    std::u32string localized_exit;
    assert(pc::localized_line(pc::row_count+3,armed,localized_exit,nullptr,true));
    assert(localized_exit==U"  もう一度押すと終了");
    using Cmd=model::Command;
    using Code=at1::settings::StatusCode;
    auto expect=[](const auto &v, std::initializer_list<Cmd> commands) {
        const auto p=model::layout(v);
        assert(p.count==commands.size()&&std::equal(commands.begin(),commands.end(),p.actions.begin()));
    };
    view.unchanged=true;
    expect(view,{Cmd::display,Cmd::audio,Cmd::controls,Cmd::advanced,Cmd::cancel});
    fits(view);
    view.packs_available=true;
    expect(view,{Cmd::display,Cmd::audio,Cmd::controls,Cmd::advanced,Cmd::packs,Cmd::cancel});
    view.section=ps2::at1_system_menu::Section::display;
    expect(view,{Cmd::resolution,Cmd::fullscreen,Cmd::render_percent,Cmd::fps,Cmd::basic});
    std::u32string ru;
    view.unchanged=false;view.fps=117;
    auto page=model::build(view,3);
    assert(page.rows[3]=="> Present cap: 117 FPS"&&page.note=="Output cap; game speed fixed");
    assert(model::russian_line(4,page,ru)&&ru==U"> Лимит FPS: 117");
    assert(model::localized_line(4,page,ru,nullptr,true)&&ru==U"> 表示上限: 117 FPS");
    view.fps=0;assert(model::build(view,3).rows[3]=="> Present cap: Unlimited");
    view.fullscreen=true;view.desktop_width=2560;view.desktop_height=1440;
    assert(model::build(view,0).rows[0]=="> Desktop: 2560 x 1440");
    view.render_percent=150;assert(model::build(view,2).note=="Larger image, scaled down");
    view.render_percent=75;assert(model::build(view,2).note=="Smaller image, scaled up");
    view.render_percent=100;assert(model::build(view,2).note=="Matches the game view");
    view.section=ps2::at1_system_menu::Section::game;view.next_widescreen=true;view.language_managed=view.next_russian=view.language_pending=true;
    expect(view,{Cmd::aspect,Cmd::language,Cmd::cursor,Cmd::apply,Cmd::basic});
    page=model::build(view,1);
    assert(page.rows[1]=="> Language: Russian *"&&model::russian_line(2,page,ru)&&ru==U"> Язык: русский *");
    view.section=ps2::at1_system_menu::Section::main;view.section=ps2::at1_system_menu::Section::audio;
    view.soundtrack_available=true;view.next_installed_soundtrack=view.soundtrack_pending=true;
    expect(view,{Cmd::audio_output,Cmd::background_audio,Cmd::soundtrack,Cmd::apply,Cmd::basic});
    page=model::build(view,2);
    assert(page.rows[2]=="> Soundtrack: Installed *"&&page.note=="Soundtrack: next launch");
    view.audio_output_default=false;
    const std::u32string_view device=U"USB headphones";
    auto &output=view.audio_output_label;
    std::copy(device.begin(),device.end(),output.name.begin());
    assert(model::build(view,0).note=="Missing: USB headphones");
    assert(pc::build(view,0).note==U"Недоступно: USB headphones");
    view.japanese=true;
    assert(pc::build(view,0).note==U"使用不可: USB headphones");
    view.japanese=false;
    output.index=2;output.count=3;
    assert(model::build(view,0).note=="#2/3: USB headphones");
    output.name.fill(U'Ж');output.name.back()=0;
    const auto shortened=pc::build(view,0).note;
    assert(shortened.size()==pc::source_line_glyphs && shortened.starts_with(U"#2/3: Ж") && shortened.ends_with(U"..."));
    view.section=ps2::at1_system_menu::Section::main;view.section=ps2::at1_system_menu::Section::packs;view.walls_available=view.next_installed_walls=view.walls_pending=true;
    page=model::build(view,4);assert(page.rows[4]=="> Wall textures: Installed *");
    assert(model::russian_line(5,page,ru)&&ru==U"> Стены: из пакета *");
    view.save_for_restart=true;
    assert(model::build(view,5).rows[5]=="> Save for restart");
    view.preview=true;
    assert(model::build(view,5).rows[5]=="> Keep / save changes"&&model::build(view,6).note=="Restore previous settings");
    view.recovery=true;
    assert(model::build(view,5).rows[5]=="> Retry restore"&&model::build(view,6).note=="Retry restore; back on success");
    view.note={Code::diagnostic,"REVERT FAILED: error"};
    assert(model::build(view,0).note=="REVERT FAILED: error"&&model::build(view,0,true).note=="Waiting for host...");
    for(const auto &[status, expected] : std::array{
        std::pair{Code::focus_reverted, U"Смена окна. Изменения отменены"},
        std::pair{Code::timeout_reverted, U"Время вышло. Настройки прежние"},
        std::pair{Code::restored, U"Прежние настройки возвращены"},
        std::pair{Code::save_conflict, U"Не сохранено. Откройте заново"}}) {
        view.note=status;
        const auto result=model::build(view,5);
        assert(result.note.size()<=model::source_line_glyphs);
        assert(model::russian_line(8,result,ru) && ru==expected);
    }
    // Opaque diagnostics cannot impersonate an outcome or countdown. The
    // semantic status owns localization even when detail happens to be English.
    view.note={Code::diagnostic,"Settings saved."};
    assert(model::russian_line(8,model::build(view,0),ru)&&ru==U"Settings saved.");
    view.note={Code::diagnostic,std::string(96,'x')};
    assert(model::build(view,0).note.size()==model::source_line_glyphs);
    std::u32string text;
    view={};
    assert(model::russian_line(0,model::build(view,0),text)&&text==U"Настройки ПК");
    assert(!model::russian_line(10,model::build(view,0),text));
    // Every newly authored setting value/help/action fits both source and
    // native glyph budgets; no clipped suffix is needed to interpret a row.
    view={};view.width=3840;view.height=2160;
    view.section=ps2::at1_system_menu::Section::display;
    for(const auto fps:{0,60,70,117,165,239,INT_MAX}) {view.fps=fps;fits(view);}
    view.section=ps2::at1_system_menu::Section::main;
    view.fullscreen=true;fits(view);
    view.section=ps2::at1_system_menu::Section::game;
    for(const auto cursor:{0,100,150,200}) {view.cursor=cursor;fits(view);}
    view.section=ps2::at1_system_menu::Section::display;
    for(bool wide:{false,true})for(bool pending:{false,true})for(const int percent:{50,75,100,125,150,200}){
        view.next_widescreen=wide;view.aspect_pending=pending;view.render_percent=percent;fits(view);
    }
    view.section=ps2::at1_system_menu::Section::audio;
    for(int background=0;background<=1;++background) {
        view.audio_background=background;
        fits(view);
    }
    view.preview=true;fits(view);view.recovery=true;fits(view);
    for(unsigned seconds=0;seconds<=15;++seconds) {
        view.note=Code::preview;view.preview_seconds=int(seconds);
        for(unsigned selected=0;selected<7;++selected) {
            const auto result=model::build(view,selected);
            assert(result.note=="Revert in "+std::to_string(seconds)+" s: keep / cancel");
            assert(model::russian_line(8,result,text)&&text.size()<=model::source_line_glyphs);
            assert(model::build(view,selected,true).note=="Waiting for host...");
        }
    }
    std::cout<<"PASS independent PC settings model: values, context, status precedence and source/native glyph limits\n";
}
