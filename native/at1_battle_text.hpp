#pragma once
#include "ps2/utf8.hpp"
#include "ps2/named_text.hpp"
#include <algorithm>
#include <array>
#include <exception>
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
inline constexpr std::array<std::string_view, 2> format_ids{"format.stats", "format.burst"};
inline constexpr std::array<std::string_view, 2> stats_fields{"current", "max"};
inline constexpr std::array<std::string_view, 1> burst_fields{"value"};

enum FormatSlot { stats_format, burst_format };
using Formats = std::array<std::optional<::ps2::named_text::Program>, format_ids.size()>;

struct Table {
    std::array<std::u32string, std::size(command_ids)> commands;
    std::array<std::u32string, std::size(name_ids)> names;
    std::array<std::u32string, std::size(heading_ids)> headings;
    std::array<std::u32string, std::size(stat_ids)> stats;
    Formats formats;
};

// The selected, successfully parsed table is the common runtime default.
// A launcher may explicitly override a group with "0" or "1"; omission is
// not an override. A labels catalog alone must not enable Russian battle ink.
struct CaptionGroups {
    bool names{}, commands{}, headings{}, stats{};
    bool operator==(const CaptionGroups &) const = default;
};
inline CaptionGroups caption_groups(const Table *words, std::string_view names = {},
    std::string_view commands = {}, std::string_view headings = {}, std::string_view stats = {}) {
    const auto enabled=[](std::string_view choice,bool fallback) {
        return choice.empty() ? fallback : choice=="1";
    };
    const auto any=[](const auto &rows) {
        return std::any_of(rows.begin(),rows.end(),[](const auto &text){return !text.empty();});
    };
    return {enabled(names,words!=nullptr),enabled(commands,words!=nullptr),
            enabled(headings,words && any(words->headings)),enabled(stats,words && any(words->stats))};
}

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
        if (row.find('\0') != std::string_view::npos || !::ps2::utf8::valid(row)) fail("invalid UTF-8");
        if (line == 1) {
            if (row != "AT1BATTLE1") fail("expected AT1BATTLE1 header");
            continue;
        }
        if (row.empty() || row.starts_with('#')) continue;
        const auto tab = row.find('\t');
        if (tab == std::string_view::npos) fail("expected ID and text separated by a tab");
        const auto id = row.substr(0, tab);
        const auto target = row.substr(tab + 1);
        const auto format = std::find(format_ids.begin(), format_ids.end(), id);
        if (format != format_ids.end()) {
            const auto slot = std::size_t(format - format_ids.begin());
            auto &program = table.formats[slot];
            if (program) fail("duplicate numeric format ID");
            const auto fields = slot == stats_format ? std::span<const std::string_view>(stats_fields) :
                                                       std::span<const std::string_view>(burst_fields);
            program = ::ps2::named_text::compile(target, fields);
            if (!program) fail("invalid named numeric format");
            continue;
        }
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
        if (::ps2::utf8::decode(target, 40, *value) != ::ps2::utf8::Error::none ||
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

// The runtime is configured once per process. A numbered widget and a label
// must observe the same bytes even if an editor changes the file between draws.
inline const Table &load_runtime(const std::filesystem::path &path) {
    struct Snapshot { Table table; std::exception_ptr error; };
    static const auto snapshot = [&] {
        try { return Snapshot{load(path), {}}; }
        catch (...) { return Snapshot{{}, std::current_exception()}; }
    }();
    if (snapshot.error) std::rethrow_exception(snapshot.error);
    return snapshot.table;
}
}
