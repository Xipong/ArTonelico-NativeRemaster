#include "at1_named_text.hpp"
#include <cassert>
#include <iostream>

int main() {
    namespace named = at1::named_text;
    constexpr std::array<std::string_view, 3> dimensions{"width", "height", "pending"};
    constexpr std::array<std::u32string_view, 3> values{U"1280", U"800", U""};
    auto setting = named::compile("Экран {width}×{height}{pending}", dimensions);
    assert(setting && named::render(*setting, values) == U"Экран 1280×800");
    constexpr std::array<std::u32string_view, 3> pending{U"1280", U"800", U" *"};
    assert(named::render(*setting, pending) == U"Экран 1280×800 *");
    assert(!named::render(*setting, pending, 12));

    constexpr std::array<std::string_view, 1> field{"value"};
    auto percentage = named::compile("{{{value}}}%", field);
    constexpr std::array<std::u32string_view, 1> amount{U"-32"};
    assert(percentage && named::render(*percentage, amount) == U"{-32}%");
    constexpr std::array<std::u32string_view, 1> literal{U"{other}%n"};
    assert(named::render(*percentage, literal) == U"{{other}%n}%");
    const auto plain = named::compile("Проверка 50%");
    assert(plain && named::render(*plain, {}) == U"Проверка 50%");
    assert(!named::render(*plain, amount));

    for (std::string_view rejected : {"{value}{value}", "{other}", "{value", "foo}", "{}",
                                      "{value}\t", "{value}\xc2\x85", "{value}\xe2\x80\xa8",
                                      "{value}\xed\xa0\x80", "{value}\xc0\x80", "literal"}) {
        assert(!named::compile(rejected, field));
    }
    constexpr std::array<std::string_view,1> invalid_schema{"value\t"};
    assert(!named::compile("{value\t}", invalid_schema));
    assert(!named::compile(std::string(97, 'a')));
    std::string oversized;
    for (unsigned i = 0; i < 65; ++i) oversized += "\xf0\x9f\x8e\xb2";
    assert(!named::compile(oversized));
    assert(named::compile(std::string(named::max_pattern_scalars, 'x')));
    constexpr std::array<std::u32string_view, 1> control{U"\t"};
    constexpr std::array<std::u32string_view, 1> invalid{U"\x110000"};
    assert(!named::render(*percentage, control));
    assert(!named::render(*percentage, invalid));
    std::cout << "PASS bounded named templates, UTF-8, escapes, and literal replacements\n";
}
