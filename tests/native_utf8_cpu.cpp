#include "../native/at1_utf8.hpp"
#include <cassert>
#include <iostream>
#include <limits>
#include <vector>
namespace utf=at1::utf8;
int main() {
    const std::string text="A Ёж 日本語 😀";
    std::u32string decoded;
    assert(utf::decode(text,10,decoded)==utf::Error::none && decoded==U"A Ёж 日本語 😀");
    std::vector<std::size_t> lengths;
    for(std::size_t at=0;at<text.size();) {
        const auto scalar=utf::next(text,at);assert(scalar.valid);lengths.push_back(scalar.bytes);at+=scalar.bytes;
    }
    assert((lengths==std::vector<std::size_t>{1,1,2,2,1,3,3,3,1,4}));
    assert(utf::valid(text) && utf::sanitize(text)==text);
    assert(!utf::next(text,text.size()).bytes && !utf::next(text,std::numeric_limits<std::size_t>::max()).bytes);
    const std::vector<std::string> bad={"\xc0\xaf","\xc1\xbf","\xe0\x80\xaf","\xf0\x80\x80\xaf", // overlong
        "\xed\xa0\x80","\xed\xbf\xbf", // surrogate range
        "\xf4\x90\x80\x80","\xf5\x80\x80\x80","\xff","\x80", // outside Unicode / stray
        "\xc2","\xe2\x82","\xf0\x90\x80","\xc2!","\xe2(\xa1"};
    for(const auto &bytes:bad) {
        decoded=U"retained";
        assert(utf::decode(bytes,100,decoded)==utf::Error::encoding && decoded==U"retained");
        assert(!utf::valid(bytes));assert(utf::valid(utf::sanitize(bytes)));
        const auto scalar=utf::next(bytes,0);assert(!scalar.valid && scalar.bytes==1);
    }
    assert(utf::sanitize("\xc2!")=="?!");
    assert(utf::sanitize("\xe2(\xa1")=="?(?");
    assert(utf::sanitize(std::string("\xe2")+"Ж") == "?Ж");
    // Exact scalar-domain boundaries, independent of any font's repertoire.
    for(const auto &bytes:std::vector<std::string>{"\x7f","\xc2\x80","\xdf\xbf","\xe0\xa0\x80",
            "\xed\x9f\xbf","\xee\x80\x80","\xef\xbf\xbf","\xf0\x90\x80\x80","\xf4\x8f\xbf\xbf"})
        assert(utf::valid(bytes));
    decoded=U"retained";assert(utf::decode(text,9,decoded)==utf::Error::capacity && decoded==U"retained");
    assert(utf::decode({},0,decoded)==utf::Error::none && decoded.empty());
    std::cout<<"PASS native UTF-8: exact scalars, boundaries, malformed recovery, bounded atomic decode\n";
}
