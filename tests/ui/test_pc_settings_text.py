"""Editable PC settings text, catalog validation and translated output."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def test_editable_pc_settings_text(tmp_path):
    source = tmp_path / "test.cpp"
    source.write_text(r'''
#include "at1_system_menu.hpp"
#include "at1_pc_settings_model.hpp"
#include "at1_player_settings.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>

namespace pc = at1::pc_settings;
namespace text = at1::pc_settings_text;
namespace ui = at1::native_ui;

void expect(unsigned index, const pc::Page &page, std::u32string_view expected,
            const text::Catalog *catalog = nullptr) {
    std::u32string out;
    assert(pc::russian_line(index, page, out, catalog));
    assert(out == expected);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    const auto parse = [](std::string_view bytes) { return text::Catalog::parse(bytes, pc::text_fields); };
    assert(!parse("unexpected version"));
    const auto empty = parse("AT1-PC-SETTINGS-LANG 1\nunknown.entry=Hi\nsettings.title=未知\n");
    assert(empty && empty->empty());
    auto catalog = parse(
        "\xef\xbb\xbf" "AT1-PC-SETTINGS-LANG 1\r\n"
        "# A custom settings file\r\n"
        "settings.title = PC Lab\r\n"
        "settings.entry = PC Lab\n"
        "display.resolution = Экран: {height} by {width}\n"
        "display.render.upscale = Render: {percent}%{pending}\n"
        "display.render.output = Render: {percent}% {percent}{pending}\n"
        "cursor.size.percent = Cursor: {value}%\n"
        "preview.countdown = {seconds}s left\n"
        "action.save_restart = Save {{next}}\n"
        "action.keep = Keep one\n"
        "action.keep = Keep two\n"
        "save.restart_done = First: value\n"
        "audio.output.named = Label without delimiter\n"
        "audio.output.default = Tool: " "\xff" "\n"
        "soundtrack.original = Sound: too many letters to fit{pending}\n"
        "soundtrack.installed = Music: active{pending}\n");
    assert(catalog && !catalog->empty());
    using Section=ps2::at1_system_menu::Section;
    using Code=at1::settings::StatusCode;
    pc::View view;
    expect(0, pc::build(view,0), U"PC Lab", &*catalog);
    expect(9, pc::build(view,6,false,true), U"  PC Lab", &*catalog);
    view.width=1920;view.height=1080;view.section=Section::display;
    expect(1, pc::build(view,0), U"> Экран: 1080 by 1920", &*catalog);
    view.render_percent=75;
    expect(3, pc::build(view,0), U"  Render: 75%", &*catalog);
    view.render_percent=100;
    expect(3, pc::build(view,2), U"> Масштаб рендера: 100%", &*catalog);
    view.section=Section::game;view.cursor=150;
    expect(3, pc::build(view,0), U"  Размер курсора: 150%", &*catalog);
    view.note=Code::preview;view.preview_seconds=7;
    expect(8, pc::build(view,0), U"7s left", &*catalog);
    view.note=Code::saved_restart;
    expect(8, pc::build(view,0), U"First: value", &*catalog);
    view.section=Section::main;view.save_for_restart=true;
    expect(5, pc::build(view,4), U"> Save {next}", &*catalog);
    view.preview=true;
    expect(5, pc::build(view,4), U"> Сохранить изменения", &*catalog);
    view={};view.section=Section::audio;view.soundtrack_available=true;view.audio_output_default=false;
    expect(1, pc::build(view,3), U"  Выход (рестарт): выбранный", &*catalog);
    view.audio_output_default=true;
    expect(1, pc::build(view,3), U"  Выход (рестарт): системный", &*catalog);
    expect(3, pc::build(view,3), U"  Музыка: оригинальная", &*catalog);
    view.next_installed_soundtrack=view.soundtrack_pending=true;
    expect(3, pc::build(view,3), U"  Music: active *", &*catalog);
    view.note={Code::diagnostic,"An unrelated host status"};
    expect(8, pc::build(view,0), U"An unrelated host status", &*catalog);
    expect(8, pc::build(view,0,true), U"Ожидание ответа...", &*catalog);
    view={};view.width=1920;view.height=1080;view.section=Section::display;
    assert(pc::build(view,0).rows[0]==U"> Разрешение: 1920 x 1080");

    std::ifstream sample(argv[1], std::ios::binary);
    const std::string sample_bytes{std::istreambuf_iterator<char>(sample), {}};
    const auto defaults = parse(sample_bytes);
    assert(defaults && !defaults->empty());
    std::istringstream sample_lines(sample_bytes);
    std::string line;
    std::getline(sample_lines, line); // version header
    while (std::getline(sample_lines, line)) {
        if (line.empty() || line.starts_with('#')) continue;
        const auto entry = parse("AT1-PC-SETTINGS-LANG 1\n" + line + "\n");
        assert(entry && !entry->empty());
    }
    for (const auto &note : pc::note_translations) {
        const auto translated=defaults->format(note.key,note.default_text,{},pc::source_line_glyphs,false);
        assert(translated.value_or(std::u32string(note.default_text))==note.default_text);
    }


}
''', encoding="utf-8")
    binary = tmp_path / "pc-settings-text"
    subprocess.run(["g++", "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
                    "-I" + str(ROOT / "upstream/runtime/runtime/include"), "-I" + str(ROOT / "upstream/runtime/core/runtime/include"), "-I" + str(ROOT / "native"),
                    "-I" + str(ROOT / "upstream/runtime/host"), "-I" + str(ROOT / "upstream/runtime/core/host"), str(source),
                    "-o", str(binary)], check=True)
    subprocess.run([str(binary), str(ROOT / "localization/pc-settings.lang")], check=True)
