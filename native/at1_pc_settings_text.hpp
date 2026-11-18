#pragma once

#include "at1_named_text.hpp"
#include "at1_utf8.hpp"
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace at1::pc_settings_text {

// The editable file contains only overrides for the add-on's own display text.
// The caller owns key and argument semantics. Input and transaction IDs never
// depend on this file.
using Fields = std::span<const std::string_view>;
using Schema = std::optional<Fields> (*)(std::string_view);
inline constexpr std::size_t max_catalog_bytes = 64 * 1024;
inline constexpr std::string_view header = "AT1-PC-SETTINGS-LANG 1";

class Catalog {
public:
    static std::optional<Catalog> parse(std::string_view bytes, Schema schema) {
        if (bytes.size() > max_catalog_bytes) return std::nullopt;
        if (bytes.starts_with("\xef\xbb\xbf")) bytes.remove_prefix(3);
        const auto first = take_line(bytes);
        if (trim(first) != header) return std::nullopt;

        Catalog catalog;
        std::set<std::string, std::less<>> seen;
        while (!bytes.empty()) {
            const auto line = trim(take_line(bytes));
            if (line.empty() || line.starts_with('#')) continue;
            const auto equal = line.find('=');
            if (equal == line.npos) continue;
            const auto key = trim(line.substr(0, equal));
            const auto fields = schema(key);
            if (!fields) continue;
            if (!seen.emplace(key).second) {
                // No definition of an ambiguous key is selected.
                const auto previous = catalog.entries_.find(key);
                if (previous != catalog.entries_.end()) catalog.entries_.erase(previous);
                continue;
            }
            const auto value = trim(line.substr(equal + 1));
            if (value.empty() || !supported(value)) continue;
            if (auto program = named_text::compile(value, *fields))
                catalog.entries_.emplace(key, std::move(*program));
        }
        return catalog;
    }

    bool empty() const { return entries_.empty(); }

    std::optional<std::u32string> format(std::string_view key, std::u32string_view base,
                                         std::initializer_list<std::u32string_view> values,
                                         std::size_t limit, bool row) const {
        const auto entry = entries_.find(key);
        if (entry == entries_.end()) return std::nullopt;
        auto rendered = named_text::render(entry->second, {values.begin(), values.size()}, limit);
        if (!rendered || rendered->empty()) return std::nullopt;
        for (const auto scalar : *rendered)
            if (!available_scalar(scalar)) return std::nullopt;
        if (row) {
            constexpr std::u32string_view separator = U": ";
            const auto split = rendered->find(separator);
            const bool has_value = base.find(separator) != base.npos;
            if (has_value != (split != rendered->npos)) return std::nullopt;
            if (has_value && (split == 0 || split + separator.size() == rendered->size() ||
                rendered->find(separator, split + separator.size()) != rendered->npos))
                return std::nullopt;
        }
        return rendered;
    }

private:
    static bool available_scalar(char32_t scalar) {
        // These scalars are covered by the independent PC font atlas.
        return (scalar >= 32 && scalar < 127) || (scalar >= U'А' && scalar <= U'я') ||
               scalar == U'Ё' || scalar == U'ё';
    }

    static bool supported(std::string_view text) {
        for (std::size_t offset = 0; offset < text.size();) {
            const auto scalar = ::at1::utf8::next(text, offset);
            if (!scalar.valid || !available_scalar(scalar.value)) return false;
            offset += scalar.bytes;
        }
        return true;
    }

    static std::string_view take_line(std::string_view &text) {
        const auto end = text.find('\n');
        const auto line = text.substr(0, end);
        text.remove_prefix(end == text.npos ? text.size() : end + 1);
        return line;
    }

    static std::string_view trim(std::string_view text) {
        const auto first = text.find_first_not_of(" \t\r");
        return first == text.npos ? std::string_view{} :
            text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
    }

    std::map<std::string, named_text::Program, std::less<>> entries_;
};
}
