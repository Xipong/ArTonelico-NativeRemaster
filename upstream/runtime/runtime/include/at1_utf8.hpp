#pragma once
// Shared UTF-8 decoding for native UI consumers. Font coverage and permitted
// controls are separate policies; valid Unicode alone never admits a glyph.
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace at1::utf8 {
struct Scalar {
    char32_t value = 0xfffd;
    std::size_t bytes = 0;
    bool valid = false;
};
// Invalid input consumes exactly one byte. In particular a broken sequence
// cannot swallow the ASCII character or valid sequence immediately after it.
// End of input consumes zero bytes. Callers choose rejection or substitution.
inline Scalar next(std::string_view text, std::size_t offset) noexcept {
    if (offset >= text.size()) return {};
    const auto first=static_cast<unsigned char>(text[offset]);
    if (first < 0x80) return {first,1,true};
    unsigned length=0;char32_t value=0,minimum=0;
    if (first>=0xc2 && first<=0xdf) {length=2;value=first&31;minimum=0x80;}
    else if (first>=0xe0 && first<=0xef) {length=3;value=first&15;minimum=0x800;}
    else if (first>=0xf0 && first<=0xf4) {length=4;value=first&7;minimum=0x10000;}
    else return {0xfffd,1,false};
    if (length > text.size()-offset) return {0xfffd,1,false};
    for (unsigned i=1;i<length;++i) {
        const auto byte=static_cast<unsigned char>(text[offset+i]);
        if ((byte&0xc0)!=0x80) return {0xfffd,1,false};
        value=(value<<6)|(byte&63);
    }
    if (value<minimum || value>0x10ffff || (value>=0xd800 && value<=0xdfff))
        return {0xfffd,1,false};
    return {value,length,true};
}
inline bool valid(std::string_view text) noexcept {
    for (std::size_t at=0;at<text.size();) {
        const auto scalar=next(text,at);if(!scalar.valid)return false;at+=scalar.bytes;
    }
    return true;
}
enum class Error { none, encoding, capacity };
// Bounded, strict and transactional. The caller's previous text survives an
// invalid sequence or a length refusal; no partial label can be published.
inline Error decode(std::string_view text, std::size_t maximum, std::u32string &out) {
    std::u32string decoded;
    for (std::size_t at=0;at<text.size();) {
        const auto scalar=next(text,at);if(!scalar.valid)return Error::encoding;
        if(decoded.size()==maximum)return Error::capacity;
        decoded.push_back(scalar.value);at+=scalar.bytes;
    }
    out=std::move(decoded);return Error::none;
}
// UI diagnostics can retain readable neighbouring text using the same byte
// boundaries as measurement. Catalog loaders use strict decode() instead.
inline std::string sanitize(std::string_view text) {
    std::string result;result.reserve(text.size());
    for(std::size_t at=0;at<text.size();) {
        const auto scalar=next(text,at);
        if(scalar.valid)result.append(text.substr(at,scalar.bytes));else result+='?';
        at+=scalar.bytes;
    }
    return result;
}
}
