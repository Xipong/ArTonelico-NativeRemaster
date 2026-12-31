#pragma once

#include "ps2/localization.hpp"
#include "ps2/utf8.hpp"
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace at1::pc_settings_text {

// The editable file contains only overrides for the add-on's own display text.
// The caller owns key and argument semantics. Input and transaction IDs never
// depend on this file.
using ps2::localization::Fields;
using Schema = std::optional<Fields> (*)(std::string_view);
inline constexpr std::size_t max_catalog_bytes = 64 * 1024;
inline constexpr std::string_view header = "AT1-PC-SETTINGS-LANG 1";

class Catalog {
public:
    static std::optional<Catalog> parse(std::string_view bytes, Schema schema) {
        auto overrides = ps2::localization::Catalog::parse(bytes, header, max_catalog_bytes, schema, supported);
        if (!overrides) return std::nullopt;
        Catalog catalog;
        catalog.overrides_ = std::move(*overrides);
        return catalog;
    }

    bool empty() const { return overrides_.empty(); }

    std::optional<std::u32string> format(std::string_view key, std::u32string_view base,
                                         std::initializer_list<std::u32string_view> values,
                                         std::size_t limit, bool row) const {
        auto rendered = overrides_.format(key, {values.begin(), values.size()}, limit);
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
            const auto scalar = ::ps2::utf8::next(text, offset);
            if (!scalar.valid || !available_scalar(scalar.value)) return false;
            offset += scalar.bytes;
        }
        return true;
    }

    ps2::localization::Catalog overrides_;
};
}
