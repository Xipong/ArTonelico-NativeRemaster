#pragma once
#include <charconv>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace at1::font_profiles {
inline constexpr char relative_path[] = "assets/fonts/profiles.json";
inline constexpr std::size_t max_bytes = 32 * 1024;

struct Profile {
    std::string id, file, face;
    int weight, em, baseline;

    // Keep registration, proportional layout and explicit file overrides with
    // their respective consumers, not in the profile catalog.
    template<class Font>
    Font config(const std::filesystem::path &root) const {
        Font out;
        out.file = root / file;
        out.face = face;
        out.weight = weight;
        out.em = em;
        out.baseline = baseline;
        return out;
    }
};

namespace detail {
using View = std::string_view;
[[noreturn]] inline void bad(const char *why) {
    throw std::runtime_error(std::string(relative_path) + ": " + why);
}
inline bool digit(char c) { return c >= '0' && c <= '9'; }
inline bool lower(char c) { return c >= 'a' && c <= 'z'; }
inline bool hex(char c) { return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

// Tokenize only enough JSON to read the runtime fields. Bound nesting and
// skip descriptive metadata as JSON values (never match a key by substring).
class Json {
    View input;
    std::size_t pos = 0;
    char peek() const { return pos < input.size() ? input[pos] : '\0'; }
    void ws() { while (pos < input.size() && View(" \r\n\t").find(peek()) != View::npos) ++pos; }
    void expect(char c) { if (!take(c)) bad("malformed JSON"); }
    View quoted() {
        const auto start = ++pos; // opening quote already checked
        while (pos < input.size()) {
            const unsigned char c = input[pos++];
            if (c == '"') return input.substr(start, pos - start - 1);
            if (c < 0x20) bad("malformed JSON string");
            if (c != '\\') continue;
            if (pos == input.size()) bad("malformed JSON escape");
            const char esc = input[pos++];
            if (esc == 'u') {
                for (int i = 0; i < 4; ++i) {
                    if (!hex(peek())) bad("malformed JSON escape");
                    ++pos;
                }
            } else if (View("\"\\/bfnrt").find(esc) == View::npos) bad("malformed JSON escape");
        }
        bad("unterminated JSON string");
    }
    void number() {
        if (peek() == '-') ++pos;
        if (!digit(peek())) bad("malformed JSON number");
        if (peek() == '0') ++pos;
        else while (digit(peek())) ++pos;
        if (peek() == '.') {
            ++pos;
            if (!digit(peek())) bad("malformed JSON number");
            while (digit(peek())) ++pos;
        }
        if (peek() == 'e' || peek() == 'E') {
            ++pos;
            if (peek() == '+' || peek() == '-') ++pos;
            if (!digit(peek())) bad("malformed JSON number");
            while (digit(peek())) ++pos;
        }
    }
public:
    explicit Json(View bytes) : input(bytes) {}
    bool take(char c) { ws(); if (peek() != c) return false; ++pos; return true; }
    void end() { ws(); if (pos != input.size()) bad("trailing JSON content"); }
    View string() {
        ws();
        if (peek() != '"') bad("expected JSON string");
        return quoted();
    }
    View value(unsigned depth = 0) {
        if (depth == 16) bad("JSON nesting limit");
        ws();
        const auto start = pos;
        const char c = peek();
        if (c == '"') quoted();
        else if (c == '{' || c == '[') {
            ++pos;
            const char close = c == '{' ? '}' : ']';
            if (!take(close)) {
                do {
                    if (c == '{') { string(); expect(':'); }
                    value(depth + 1);
                } while (take(','));
                expect(close);
            }
        } else if (c == '-' || digit(c)) number();
        else {
            const View literal = c == 't' ? "true" : c == 'f' ? "false" : c == 'n' ? "null" : "";
            if (literal.empty() || !input.substr(pos).starts_with(literal)) bad("malformed JSON value");
            pos += literal.size();
        }
        return input.substr(start, pos - start);
    }
    std::map<View, View> object() {
        std::map<View, View> out;
        expect('{');
        if (!take('}')) {
            do {
                const auto key = string();
                if (key.find('\\') != View::npos) bad("escaped catalog key");
                expect(':');
                if (!out.emplace(key, value()).second) bad("duplicate catalog key");
            } while (take(','));
            expect('}');
        }
        end();
        return out;
    }
};

inline View field(const std::map<View, View> &fields, View key) {
    const auto it = fields.find(key);
    if (it == fields.end()) throw std::runtime_error(std::string(relative_path) + ": missing " + std::string(key));
    return it->second;
}
inline View text(View v) {
    Json json(v);
    const auto s = json.string();
    json.end();
    if (s.empty()) bad("empty runtime string");
    for (unsigned char c : s) if (c < 32 || c > 126 || c == '\\') bad("expected literal ASCII runtime string");
    return s;
}
inline int integer(View v, int low, int high) {
    int n = 0;
    const auto result = std::from_chars(v.data(), v.data() + v.size(), n);
    if (result.ec != std::errc{} || result.ptr != v.data() + v.size() || n < low || n > high)
        bad("invalid weight/em/baseline");
    return n;
}
inline bool id(View s) {
    if (s.empty() || s.size() > 64) return false;
    for (char c : s) if (!lower(c) && !digit(c) && c != '-') return false;
    return true;
}
inline bool font_path(View s) {
    constexpr View prefix = "assets/fonts/";
    if (!s.starts_with(prefix) || !s.ends_with(".ttf") || s.size() > 240) return false;
    s.remove_prefix(prefix.size());
    s.remove_suffix(4);
    bool in_part = false;
    for (char c : s) {
        if (c == '/' && in_part) in_part = false;
        else if (lower(c) || (c >= 'A' && c <= 'Z') || digit(c) || c == '_' || c == '-') in_part = true;
        else return false;
    }
    return in_part;
}
}

struct Catalog {
    std::string default_id;
    std::vector<Profile> profiles;

    const Profile *find(std::string_view id) const {
        if (id.empty()) id = default_id;
        for (const auto &profile : profiles) if (profile.id == id) return &profile;
        return nullptr;
    }
};

inline Catalog parse(std::string_view bytes) {
    using namespace detail;
    if (bytes.empty() || bytes.size() > max_bytes) bad("catalog size bound");
    const auto fields = Json(bytes).object();
    if (text(field(fields, "format")) != "artonelico-typography-profiles-v1" ||
        text(field(fields, "path_base")) != "project_root") bad("unsupported catalog format/path_base");
    Catalog catalog{std::string(text(field(fields, "default_profile"))), {}};
    if (!id(catalog.default_id)) bad("invalid default_profile");
    Json rows(field(fields, "profiles"));
    if (!rows.take('[')) bad("expected profiles array");
    do {
        if (catalog.profiles.size() == 32) bad("profile count bound");
        const auto row = Json(rows.value()).object();
        const auto profile_id = text(field(row, "id"));
        const auto file = text(field(row, "file"));
        const auto family = text(field(row, "family"));
        if (!id(profile_id) || catalog.find(profile_id) || !font_path(file) || family.size() > 31 ||
            field(row, "italic") != "false") bad("invalid or duplicate profile id/file/family/italic");
        catalog.profiles.push_back({std::string(profile_id), std::string(file), std::string(family),
            integer(field(row, "weight"), 100, 900), integer(field(row, "em_height_px"), 1, 24),
            integer(field(row, "baseline_from_tile_top_px"), 0, 24)});
    } while (rows.take(','));
    if (!rows.take(']')) bad("malformed profiles array");
    rows.end();
    if (!catalog.find({})) bad("default_profile is not present in profiles");
    return catalog;
}

inline Catalog load(const std::filesystem::path &root) {
    const auto path = root / relative_path;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) detail::bad("catalog missing or unreadable");
    std::ifstream input(path, std::ios::binary);
    if (!input) detail::bad("catalog missing or unreadable");
    std::string bytes(max_bytes + 1, '\0');
    input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (input.bad()) detail::bad("catalog read failed");
    bytes.resize(static_cast<std::size_t>(input.gcount()));
    return parse(bytes);
}
}
