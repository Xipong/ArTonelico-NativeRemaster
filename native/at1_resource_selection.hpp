#pragma once
// Source choice only. Text, DDS and PCM parsers retain their own format/source
// admission and lifetimes. Selecting a file does not certify its contents.
#include "ps2/utf8.hpp"
#include <array>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace at1::resource_selection {
namespace fs = std::filesystem;
enum class Origin { original, replacement };
enum class Shape { file, directory };
struct Source {
    Origin origin = Origin::original;
    fs::path path;
    bool replaced() const { return origin == Origin::replacement; }
};
inline void require(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error("resource source: " + why);
}
inline std::string utf8_path(const fs::path &path) {
    const auto bytes=path.u8string();return {bytes.begin(),bytes.end()};
}
// Every runtime adapter consumes the same choice: empty is original, otherwise
// exactly this absolute file/directory. Never search neighbouring/default packs.
inline Source select(const fs::path &path) {
    if (path.empty()) return {};
    require(path.is_absolute(), "replacement requires an absolute path");
    return {Origin::replacement,path.lexically_normal()};
}
inline Source select_utf8(std::string_view path) {
    require(::ps2::utf8::valid(path) && path.find('\0')==path.npos, "path must be UTF-8 without NUL");
    return select(fs::path(std::u8string(path.begin(),path.end())));
}
inline void no_links(const fs::path &path) {
    auto at=path;
#ifdef _WIN32
    // The volume/share is the traversal root, not a descendant reparse point.
    // Win32 does not admit GetFileAttributesW on a bare UNC server/share.
    auto volume=at.root_path();
    require(at.is_absolute() && !volume.empty(), "replacement requires an absolute path");
    if (at.root_name().native().starts_with(L"\\\\")) {
        const auto relative=at.relative_path();
        require(!relative.empty(), "UNC replacement path requires a share");
        volume /= *relative.begin();
    }
    if (!at.has_filename()) at=at.parent_path();
#endif
    while (!at.empty()) {
#ifdef _WIN32
        if (at==volume) break;
        const auto attributes=GetFileAttributesW(at.c_str());
        require(attributes!=INVALID_FILE_ATTRIBUTES, "path is missing or inaccessible");
        require(!(attributes&FILE_ATTRIBUTE_REPARSE_POINT), "path traverses a link/junction");
#else
        std::error_code error;
        const auto status=fs::symlink_status(at,error);
        require(!error && fs::exists(status), "path is missing or inaccessible");
        require(!fs::is_symlink(status), "path traverses a link");
#endif
        const auto parent=at.parent_path();if(parent==at)break;at=parent;
    }
}
inline void verify(const Source &source, Shape shape) {
    if (!source.replaced()) return;
    no_links(source.path);
    std::error_code error;
    const auto status=fs::status(source.path,error);
    require(!error && (shape==Shape::file ? fs::is_regular_file(status) : fs::is_directory(status)),
            shape==Shape::file ? "selected source must be a regular file" : "selected source must be a directory");
}
enum class Slot : std::size_t { text, ui_text, text_edits, textures, texture_locale,
                              texture_fixes, music, labels, battle_text, movie_subtitles, save_backgrounds,
                              crystal_help, count };
struct SlotInfo {
    const char *name, *setting, *environment;
    Shape shape;
};
inline constexpr std::array<SlotInfo,static_cast<std::size_t>(Slot::count)> slots{{
    {"text", "text_package", "PS2_AT1_TEXT_PACKAGE", Shape::file},
    {"ui_text", "ui_text_package", "PS2_AT1_UI_PACKAGE", Shape::file},
    {"text_edits", "text_edits", "PS2_AT1_TEXT_EDITS", Shape::file},
    {"textures", "textures", "PS2_NATIVE_TEXTURES", Shape::directory},
    {"texture_locale", "", "PS2_AT1_TEXTURE_LOCALE_ROOT", Shape::directory},
    {"texture_fixes", "", "PS2_AT1_TEXTURE_FIXES_ROOT", Shape::directory},
    {"music", "music_pack", "AT1_LOSSLESS_MUSIC", Shape::file},
    {"labels", "native_labels_package", "PS2_AT1_NATIVE_LABELS", Shape::file},
    {"battle_text", "battle_text", "PS2_AT1_BATTLE_TEXT", Shape::file},
    {"movie_subtitles", "", "PS2_AT1_MOVIE_SUBTITLES", Shape::file},
    {"save_backgrounds", "", "PS2_AT1_SAVE_BG_LOCALE", Shape::file},
    {"crystal_help", "", "PS2_AT1_CRYSTAL_HELP", Shape::file},
}};
// A single selected pack is a complete source choice. Missing rows and the
// literal 'original' both select original data, never a previously chosen pack.
// Construction is transactional; callers publish only a successfully loaded Pack.
class Pack {
public:
    static constexpr std::size_t maximum_bytes=64*1024, maximum_line=4096;
    const Source &source(Slot slot) const { return sources_.at(static_cast<std::size_t>(slot)); }
    static Pack load(const fs::path &manifest) {
        const auto selected=select(manifest);
        require(selected.replaced(), "pack manifest is empty");verify(selected,Shape::file);
        std::ifstream input(selected.path,std::ios::binary);
        require(bool(input), "cannot open pack manifest");
        std::string text(maximum_bytes+1,'\0');
        input.read(text.data(),static_cast<std::streamsize>(text.size()));
        require(!input.bad() && input.gcount()<=static_cast<std::streamsize>(maximum_bytes), "pack exceeds 64 KiB or cannot be read");
        text.resize(static_cast<std::size_t>(input.gcount()));
        require(::ps2::utf8::valid(text) && text.find('\0')==text.npos, "pack must be UTF-8 without NUL");
        if(text.starts_with("\xef\xbb\xbf"))text.erase(0,3);
        std::istringstream rows(text);std::string line;
        require(bool(std::getline(rows,line)), "pack header is missing");
        if(!line.empty() && line.back()=='\r')line.pop_back();
        require(line=="AT1_RESOURCE_SOURCES_V1", "expected AT1_RESOURCE_SOURCES_V1 header");
        Pack pending;
        std::array<bool,slots.size()> seen{};
        while(std::getline(rows,line)) {
            if(!line.empty() && line.back()=='\r')line.pop_back();
            require(line.size()<=maximum_line, "pack row exceeds 4096 bytes");
            const auto begin=line.find_first_not_of(" \t");
            if(begin==line.npos || line[begin]=='#')continue;
            std::istringstream fields(line);std::string key,value,extra;
            require(bool(fields>>key), "missing resource kind");
            std::size_t index=0;while(index<slots.size() && key!=slots[index].name)++index;
            require(index<slots.size(), "unknown resource kind: "+key);
            require(!seen[index], "duplicate resource kind: "+key);seen[index]=true;
            fields>>std::ws;
            const bool quoted=fields.peek()=='"';
            require(bool(fields>>std::quoted(value)) && !(fields>>extra), "expected original or one quoted relative path: "+key);
            if(!quoted && value=="original")continue;
            require(quoted && !value.empty(), "replacement path must be nonempty and quoted: "+key);
            // Forward slashes are the portable separator. Reject Win32 roots,
            // ADS, controls and traversal even when validating a pack on Linux.
            require(value.find_first_of("\\:\r\n\t") == value.npos && value.front()!='/', "replacement path must be portable and relative: "+key);
            for(const auto ch:value)require(static_cast<unsigned char>(ch)>=32, "control in source path");
            const auto relative=fs::path(std::u8string(value.begin(),value.end()));
            require(!relative.is_absolute() && !relative.has_root_name(), "replacement path must be relative: "+key);
            for(const auto &part:relative)require(part!=".." && part!=".", "source path traversal is forbidden: "+key);
            auto source=select(selected.path.parent_path()/relative);
            verify(source,slots[index].shape);
            pending.sources_[index]=std::move(source);
        }
        require(!pending.source(Slot::ui_text).replaced() || pending.source(Slot::text).replaced(), "ui_text requires text");
        require(!pending.source(Slot::text_edits).replaced() || pending.source(Slot::text).replaced(), "text_edits requires text");
        require(!pending.source(Slot::battle_text).replaced() || pending.source(Slot::labels).replaced(), "battle_text requires labels");
        return pending;
    }
    // This table is also the runtime handoff. Disabled entries remain explicit
    // empty values so inherited selections cannot reactivate an omitted source.
    std::map<std::string,std::string> environment() const {
        std::map<std::string,std::string> result;
        for(std::size_t i=0;i<slots.size();++i)result[slots[i].environment]=utf8_path(sources_[i].path);
        return result;
    }
    template<class Char>
    void apply_settings(std::map<std::basic_string<Char>,std::basic_string<Char>> &settings) const {
        using Text=std::basic_string<Char>;
        const auto key=[](const char *value){Text text;while(*value)text+=Char(*value++);return text;};
        for(std::size_t i=0;i<slots.size();++i) {
            if(!*slots[i].setting)continue;
            Text value;
            if constexpr(sizeof(Char)==1)value=utf8_path(sources_[i].path);
            else value=sources_[i].path.wstring();
            if(value.empty() && (i==static_cast<std::size_t>(Slot::text_edits) || i==static_cast<std::size_t>(Slot::battle_text)))value=key("off");
            settings[key(slots[i].setting)]=std::move(value);
        }
        // No bundled text group or installed art/music may complete this pack.
        settings[key("wall_textures")]=key("original");settings[key("soundtrack")]=key("original");
        settings.erase(key("native_battle_names"));settings.erase(key("native_battle_commands"));
        if(source(Slot::text).replaced()) {
            settings[key("text_mode")]=key("present");
            settings[key("text_proportional")]=key("1");
        } else {
            settings.erase(key("text_mode"));settings.erase(key("text_font_profile"));settings.erase(key("text_proportional"));
        }
    }
private:
    std::array<Source,slots.size()> sources_{};
};
} // namespace at1::resource_selection
