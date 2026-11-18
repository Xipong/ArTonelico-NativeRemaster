#pragma once
#include "at1_utf8.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace at1::battle_text {
inline constexpr std::string_view command_ids[] = {
    "battle.command.attack", "battle.command.skill", "battle.command.defend", "battle.command.item",
    "battle.command.sing", "battle.command.change_song", "battle.command.execute_song",
    "battle.command.retreat", "battle.command.cancel", "battle.command.wait",
};
inline constexpr std::string_view name_ids[] = {
    "battle.name.lyner", "battle.name.orica", "battle.name.misha", "battle.name.jack",
    "battle.name.krusche", "battle.name.radolf", "battle.name.ayatane", "battle.name.shurelia",
};
inline constexpr std::string_view heading_ids[] = {"heading.reyvateil", "heading.commands"};
inline constexpr std::string_view stat_ids[] = {"stat.hp", "stat.mp"};

struct Table {
    std::array<std::u32string, std::size(command_ids)> commands;
    std::array<std::u32string, std::size(name_ids)> names;
    std::array<std::u32string, std::size(heading_ids)> headings;
    std::array<std::u32string, std::size(stat_ids)> stats;
};

inline std::u32string_view text_or(std::u32string_view edited, std::u32string_view original) {
    return edited.empty() ? original : edited;
}
inline Table parse(std::string_view data) {
    if (data.starts_with("\xef\xbb\xbf")) data.remove_prefix(3);
    if (data.empty()) throw std::runtime_error("battle text file is empty");
    Table table;
    for (unsigned line = 1; !data.empty(); ++line) {
        const auto end = data.find('\n');
        auto row = data.substr(0, end);
        data = end == std::string_view::npos ? std::string_view{} : data.substr(end + 1);
        if (row.ends_with('\r')) row.remove_suffix(1);
        const auto fail = [&](std::string_view message) {
            throw std::runtime_error("battle text line " + std::to_string(line) + ": " + std::string(message));
        };
        if (row.find('\0') != std::string_view::npos || !utf8::valid(row)) fail("invalid UTF-8");
        if (line == 1) {
            if (row != "AT1BATTLE1") fail("expected AT1BATTLE1 header");
            continue;
        }
        if (row.empty() || row.starts_with('#')) continue;
        const auto tab = row.find('\t');
        if (tab == std::string_view::npos) fail("expected ID and text separated by a tab");
        const auto id = row.substr(0, tab);
        const auto target = row.substr(tab + 1);
        const auto find = [id](const auto &ids, auto &values) -> std::u32string * {
            const auto found = std::find(std::begin(ids), std::end(ids), id);
            return found == std::end(ids) ? nullptr : &values[std::size_t(found - std::begin(ids))];
        };
        auto *value = find(command_ids, table.commands);
        if (!value) value = find(name_ids, table.names);
        if (!value) value = find(heading_ids, table.headings);
        if (!value) value = find(stat_ids, table.stats);
        if (!value) fail("unknown caption ID");
        if (!value->empty()) fail("duplicate caption ID");
        if (utf8::decode(target, 40, *value) != utf8::Error::none ||
            value->find_first_not_of(U' ') == std::u32string::npos)
            fail("expected a nonblank caption of up to 40 characters");
        for (const auto scalar : *value)
            if (!((scalar >= 32 && scalar <= 126) || (scalar >= U'А' && scalar <= U'я') ||
                  scalar == U'Ё' || scalar == U'ё')) fail("expected printable ASCII or Russian letters");
    }
    return table;
}
inline Table load(const std::filesystem::path &path) {
    constexpr std::streamoff max_bytes = 16 * 1024;
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("cannot open editable battle text");
    const auto size = file.tellg();
    if (size <= 0 || size > max_bytes) throw std::runtime_error("battle text size must be 1..16384 bytes");
    std::string bytes(std::size_t(size), '\0');
    file.seekg(0);
    if (!file.read(bytes.data(), size) || file.peek() != std::char_traits<char>::eof())
        throw std::runtime_error("battle text file changed during read");
    return parse(bytes);
}
}
