"""Synthetic PC settings localization, including the normal host loader."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def test_editable_pc_settings_text_and_host_loader(tmp_path):
    window = (ROOT / "upstream/runtime/host/window.cpp").read_text()
    start = window.index("void load_pc_settings_text(")
    loader = window[start:window.index("\nbool g_system_settings", start)]
    source = tmp_path / "test.cpp"
    source.write_text(r'''
#include "at1_system_menu.hpp"
#include "at1_player_settings.hpp"
#include "quickmenu.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>

namespace pc = at1::pc_settings;
namespace text = at1::pc_settings_text;
namespace ui = at1::native_ui;

std::optional<text::Catalog> installed;
ui::Raster bitmap = nullptr;

void ps2::at1_system_menu::host_set_pc_settings_text(text::Catalog catalog, ui::Raster raster) {
    installed = std::move(catalog);
    bitmap = raster;
}
''' + loader + r'''
void expect(unsigned index, std::string_view source, std::u32string_view expected,
            const text::Catalog *catalog = nullptr) {
    std::u32string out;
    assert(pc::russian_line(index, source, out, catalog));
    assert(out == expected);
}

int main(int argc, char **argv) {
    assert(argc == 3);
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
        "display.queue.frames = Queue: {frames} frames\n"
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
    expect(0, "PC SETTINGS", U"PC Lab", &*catalog);
    expect(9, "> PC settings", U"> PC Lab", &*catalog);
    expect(1, "> Resolution: 1920 x 1080", U"> Экран: 1080 by 1920", &*catalog);
    expect(2, "  Render: 75% (upscale) *", U"  Render: 75% *", &*catalog);
    expect(2, "  Render: 75% (upscale)", U"  Render: 75%", &*catalog);
    expect(2, "> Render: 100% (output)", U"> Масштаб рендера: 100%", &*catalog);
    expect(1, "  Cursor size: 150%", U"  Размер курсора: 150%", &*catalog);
    expect(4, "  Queue: 2 frames", U"  Queue: 2 frames", &*catalog);
    expect(8, "Revert in 7 s: keep / cancel", U"7s left", &*catalog);
    expect(8, "Saved. Restart to apply.", U"First: value", &*catalog);
    expect(6, "> Save for restart", U"> Save {next}", &*catalog);
    expect(6, "> Keep / save changes", U"> Сохранить изменения", &*catalog);
    expect(4, "  Output (restart): Named", U"  Выход (рестарт): выбранный", &*catalog);
    expect(4, "  Output (restart): Default", U"  Выход (рестарт): системный", &*catalog);
    expect(5, "  Soundtrack: Original", U"  Музыка: оригинальная", &*catalog);
    expect(5, "  Soundtrack: Installed *", U"  Music: active *", &*catalog);
    expect(8, "An unrelated host status", U"An unrelated host status", &*catalog);
    expect(8, "Waiting for host...", U"Ожидание ответа...", &*catalog);
    auto view = pc::View{};
    view.width = 1920; view.height = 1080; view.advanced = view.audio = true;
    assert(pc::build(view, 0).rows[0] == "> Resolution: 1920 x 1080");

    std::ifstream sample(argv[2], std::ios::binary);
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
    for (const auto &note : pc::note_translations)
        expect(8, note.source, note.default_text, &*defaults);

    const std::filesystem::path settings = std::filesystem::path(argv[1]) / "player-settings.ini";
    const auto file = settings.parent_path() / "pc-settings.lang";
    load_pc_settings_text(settings);
    assert(!installed && !std::filesystem::exists(file));
    {
        std::ofstream out(file, std::ios::binary);
        out << "AT1-PC-SETTINGS-LANG 1\nsettings.title = Native options\n";
    }
    load_pc_settings_text(settings);
    assert(installed && bitmap && !std::filesystem::exists(settings));
    expect(0, "PC SETTINGS", U"Native options", &*installed);
    ui::Glyph glyph;
    assert(bitmap(U'A', glyph) && glyph.advance == 12);
    assert(std::any_of(glyph.alpha4.begin(), glyph.alpha4.end(), [](auto a) { return a != 0; }));
    assert(!bitmap(U'Ж', glyph));

    installed.reset();
    {
        std::ofstream out(file, std::ios::binary);
        out << "AT1-PC-SETTINGS-LANG 1\nsettings.title = Native options\n"
            << std::string(text::max_catalog_bytes, 'x');
    }
    load_pc_settings_text(settings);
    assert(!installed);
    const auto destination = settings.parent_path() / "other.lang";
    std::filesystem::rename(file, destination);
    std::filesystem::create_symlink(destination, file);
    load_pc_settings_text(settings);
    assert(!installed);
}
''', encoding="utf-8")
    binary = tmp_path / "pc-settings-text"
    subprocess.run(["g++", "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
                    "-I" + str(ROOT / "upstream/runtime/runtime/include"), "-I" + str(ROOT / "native"),
                    "-I" + str(ROOT / "upstream/runtime/host"), str(source),
                    str(ROOT / "upstream/runtime/host/quickmenu.cpp"), "-o", str(binary)], check=True)
    subprocess.run([str(binary), str(tmp_path), str(ROOT / "localization/pc-settings.lang")], check=True)


def test_pc_settings_text_source_ownership():
    name = "at1_pc_settings_text.hpp"
    assert (ROOT / "native" / name).is_file()
    assert not (ROOT / "upstream/runtime/runtime/include" / name).exists()
    assert not (ROOT / "upstream/runtime/runtime/include/at1_pc_settings_model.hpp").exists()
