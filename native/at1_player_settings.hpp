#pragma once
#ifndef AT1_PLAYER_SETTINGS_HPP
#define AT1_PLAYER_SETTINGS_HPP
// Canonical UTF-8 [launcher] overlay shared by the native entrypoint and in-game menu.
#include "at1_utf8.hpp"
#include <algorithm>
#include <cstdint>
#include <chrono>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif
namespace at1_player_settings {
namespace fs = std::filesystem;
using Settings = std::map<std::string, std::string>;
struct Conflict : std::runtime_error {
    Conflict() : std::runtime_error("player settings changed externally; reopen the menu") {}
};
// Shared suggestions for every settings UI. Custom nonnegative rates remain
// valid; 0 removes only the presentation cap, never the game/audio limiter.
inline const std::vector<std::string> presentation_modes{"auto","fifo","mailbox","immediate","relaxed"};
inline const std::vector<int> audio_buffers{256,512,1024,2048};
inline const std::vector<int> presentation_rates{30, 60, 90, 120, 144, 165, 200, 240, 360, 0};
inline constexpr int default_render_percent=100;
inline const std::vector<int> render_percentages{50,75,100,125,150,200};
template<class Char> inline int parse_render_percent(std::basic_string_view<Char> text) {
    if(text.empty()||text.size()>3||text.front()==Char('0'))return 0;
    int value=0;
    for(const auto ch:text){if(ch<Char('0')||ch>Char('9'))return 0;value=value*10+int(ch-Char('0'));}
    return std::find(render_percentages.begin(),render_percentages.end(),value)!=render_percentages.end()?value:0;
}
inline void require(bool ok, const std::string &why) { if (!ok) throw std::runtime_error(why); }
inline const std::set<std::string> player_keys{"textures","music_pack","resource_pack","audio_mode","audio_device","background_audio","audio_buffer","profile","width","height","render_percent","widescreen","fullscreen","language","wall_textures","soundtrack","fps_limit","present_mode","frame_latency","cursor_scale","no_limit"};
inline bool ini_key(const std::string &key) {
    static const std::set<std::string> startup_keys{
        "user_data", "text_package", "ui_text_package", "text_edits", "battle_text",
        "native_labels_package", "native_battle_names", "native_battle_commands",
        "text_mode", "text_font_profile", "text_proportional", "skip_opening"
    };
    return player_keys.contains(key) || startup_keys.contains(key);
}
inline void valid_utf8(const std::string &text) {
    require(text.find('\0') == text.npos, "NUL in INI");
    require(at1::utf8::valid(text), "INI must be valid UTF-8 (optional UTF-8 BOM)");
}
// Exact enumerated device names, never driver-specific paths/network endpoints.
// Empty explicitly requests SDL's default. Bound and validate both frontend
// UTF-16 and canonical UTF-8 before persistence/environment construction.
template<class Char> inline void valid_audio_device(const std::basic_string<Char>& name) {
    require(name.size()<=1024,"audio_device name is too long");
    require(name.empty()||(name.front()!=Char(' ')&&name.back()!=Char(' ')),"audio_device must not have surrounding spaces");
    for(const auto ch:name)require(std::uint32_t(ch)>=32&&std::uint32_t(ch)!=127,"audio_device contains a control character");
    if constexpr(sizeof(Char)==1)valid_utf8(std::string(name.begin(),name.end()));
    else {
        std::size_t bytes=0;
        for(std::size_t i=0;i<name.size();++i) {
            std::uint32_t cp=std::uint32_t(name[i]);
            if constexpr(sizeof(Char)==2)if(cp>=0xd800&&cp<=0xdbff) {
                require(++i<name.size(),"audio_device contains invalid UTF-16");const auto low=std::uint32_t(name[i]);
                require(low>=0xdc00&&low<=0xdfff,"audio_device contains invalid UTF-16");cp=0x10000+((cp-0xd800)<<10)+(low-0xdc00);
            }
            require(cp<=0x10ffff&&!(cp>=0xd800&&cp<=0xdfff),"audio_device contains invalid Unicode");
            bytes+=cp<128?1:cp<2048?2:cp<65536?3:4;
        }
        require(bytes<=1024,"audio_device UTF-8 name is too long");
    }
}
template<class Char>
int master_volume(const std::basic_string<Char>& value) {
    require(!value.empty() && value.size() <= 3, "master_volume must be 0..100");
    int percent = 0;
    for (Char ch : value) {
        require(ch >= Char('0') && ch <= Char('9'), "master_volume must be 0..100");
        percent = percent * 10 + int(ch - Char('0'));
    }
    require(percent <= 100, "master_volume must be 0..100");
    return percent;
}
// Native output policy; buffer is requested at the next device startup, not a
// guarantee of hardware latency. Existing source/game clocks are independent.
template<class Char>
inline std::map<std::basic_string<Char>,std::basic_string<Char>> audio_environment(
    const std::map<std::basic_string<Char>,std::basic_string<Char>>& values) {
    using Text=std::basic_string<Char>;
    const auto text=[](const char*p){Text out;while(*p)out.push_back(Char(*p++));return out;};
    const auto read=[&](const char*key,const char*fallback){auto i=values.find(text(key));return i==values.end()?text(fallback):i->second;};
    const auto background=read("background_audio","play"),buffer=read("audio_buffer","1024"),device=read("audio_device","");
    const auto volume=read("master_volume","100");
    master_volume(volume);
    valid_audio_device(device);
    require(background==text("play")||background==text("mute"),"background_audio must be play or mute");
    require(buffer==text("256")||buffer==text("512")||buffer==text("1024")||buffer==text("2048"),"audio_buffer must be 256, 512, 1024 or 2048 frames");
    return {{text("PS2_MASTER_VOLUME"),volume},{text("PS2_AUDIO_BACKGROUND"),background},{text("PS2_AUDIO_BUFFER"),buffer},{text("PS2_AUDIO_DEVICE"),device}};
}
template<class Char>
inline std::optional<int> frame_latency(const std::basic_string<Char> &text) {
    if(text.size()!=1 || text.front()<Char('0') || text.front()>Char('8'))return std::nullopt;
    return int(text.front()-Char('0'));
}
// Canonical advanced presentation configuration, shared by native launcher/GUI.
// Auto adds no override: the backend keeps its supported-mode/default policy.
template<class Char>
inline std::map<std::basic_string<Char>,std::basic_string<Char>> presentation_environment(
    const std::map<std::basic_string<Char>,std::basic_string<Char>>& values) {
    using Text=std::basic_string<Char>;
    const auto text=[](const char*p){Text out;while(*p)out.push_back(Char(*p++));return out;};
    const auto read=[&](const char*key,const char*fallback){auto i=values.find(text(key));return i==values.end()?text(fallback):i->second;};
    const auto mode=read("present_mode","auto"),latency=read("frame_latency","0");
    require(mode==text("auto")||mode==text("fifo")||mode==text("mailbox")||mode==text("immediate")||mode==text("relaxed"),
            "present_mode must be auto, fifo, mailbox, immediate or relaxed");
    require(frame_latency(latency).has_value(),"frame_latency must be 0..8 (0 = auto)");
    std::map<Text,Text> environment;
    if(mode!=text("auto"))environment[text("PS2_PRESENT_MODE")]=mode;
    if(latency!=text("0"))environment[text("PS2_FRAME_LATENCY")]=latency;
    return environment;
}
inline std::string trim(const std::string &s) {
    const auto a=s.find_first_not_of(" \t\r\n"), b=s.find_last_not_of(" \t\r\n");
    return a==std::string::npos ? std::string{} : s.substr(a,b-a+1);
}
inline std::string lower(std::string s) { for (auto &c:s) if(c>='A'&&c<='Z')c+=32; return s; }
inline Settings parse(std::string text) {
    require(text.size()<=65536,"INI exceeds 64 KiB"); valid_utf8(text);
    if(text.rfind("\xef\xbb\xbf",0)==0)text.erase(0,3);
    Settings result; std::string section;
    for(std::size_t at=0;at<text.size();) {
        auto end=text.find('\n',at);if(end==std::string::npos)end=text.size();
        auto line=trim(text.substr(at,end-at));at=end+1;
        if(line.empty()||line[0]==';'||line[0]=='#')continue;
        if(line[0]=='['&&line.back()==']'){section=lower(line.substr(1,line.size()-2));require(section=="launcher","unknown INI section");continue;}
        auto eq=line.find('=');require(section=="launcher"&&eq!=std::string::npos,"invalid INI line/section");
        auto key=lower(trim(line.substr(0,eq))),value=trim(line.substr(eq+1));
        require(ini_key(key) && result.emplace(key,value).second, "unknown/duplicate INI key: "+key);
    }
    return result;
}
inline void no_reparse(const fs::path &path) {
    require(path.is_absolute(),"reparse guard requires an absolute path");
    auto at=path,root=path.root_path();
#ifdef _WIN32
    if(at.root_name().wstring().rfind(L"\\\\",0)==0){auto rel=at.relative_path();require(!rel.empty(),"UNC path requires a share");root/=*rel.begin();}
#endif
    if(!at.has_filename())at=at.parent_path();
    while(!at.empty()&&at!=root){
#ifdef _WIN32
        auto attr=GetFileAttributesW(at.c_str());require(attr==INVALID_FILE_ATTRIBUTES||!(attr&FILE_ATTRIBUTE_REPARSE_POINT),"user-data may not traverse symlinks/junctions");
#else
        std::error_code ec; const auto status=fs::symlink_status(at,ec);
        require(!ec||ec==std::errc::no_such_file_or_directory,"cannot inspect settings path");
        require(!fs::is_symlink(status),"user-data may not traverse symlinks/junctions");
#endif
        const auto parent=at.parent_path();if(parent==at)break;at=parent;
    }
}
inline Settings read(const fs::path &path,bool required=false) {
    no_reparse(path);std::error_code ec;const bool exists=fs::exists(path,ec);
    require(!ec,"cannot inspect INI");if(!exists){require(!required,"INI not found");return {};}
    require(fs::is_regular_file(path)&&fs::file_size(path)<=65536,"INI exceeds 64 KiB or is not a regular file");
    std::ifstream in(path,std::ios::binary);require(bool(in),"cannot open INI read-only");
    std::string text(65537,'\0');in.read(text.data(),std::streamsize(text.size()));text.resize(std::size_t(in.gcount()));require(!in.bad(),"cannot read INI");return parse(text);
}
inline Settings read_player(const fs::path &path) {
    auto s=read(path);for(const auto &[key,value]:s){(void)value;require(player_keys.count(key),"unsupported player setting: "+key);}return s;
}
inline void valid_ini_value(const std::string &value) {
    require(value.find_first_of("\r\n")==std::string::npos && value==trim(value),"invalid persisted setting");
    valid_utf8(value);
}
inline std::string serialize(const Settings &values) {
    std::string bytes="[launcher]\r\n";
    for(const auto &[key,value]:values) {
        require(ini_key(key),"invalid persisted setting");
        valid_ini_value(value);
        bytes+=key+'='+value+"\r\n";
    }
    require(bytes.size()<=65536,"INI exceeds 64 KiB");return bytes;
}
// Commit only after the caller has checked the snapshot it originally edited.
template<class Verify>
inline void replace_settings_file(const fs::path &path, std::string_view bytes, Verify verify) {
    no_reparse(path);
    require(!fs::is_directory(path), "settings destination is a directory");
    fs::create_directories(path.parent_path());
    no_reparse(path);
#ifdef _WIN32
    auto temporary = path;
    temporary += L".new-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetCurrentThreadId())
        + L"-" + std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count());
    no_reparse(temporary);
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    require(file != INVALID_HANDLE_VALUE, "cannot create temporary settings file");
    DWORD count = 0;
    const bool written = bytes.size() <= MAXDWORD &&
        WriteFile(file, bytes.data(), DWORD(bytes.size()), &count, nullptr) &&
        count == bytes.size() && FlushFileBuffers(file);
    const bool closed = CloseHandle(file) != 0;
#else
    auto temporary = path.string() + ".new-XXXXXX";
    int fd = ::mkstemp(temporary.data());
    require(fd >= 0, "cannot create temporary settings file");
    std::size_t done = 0;
    unsigned interruptions = 0;
    while (done < bytes.size()) {
        const auto count = ::write(fd, bytes.data() + done, bytes.size() - done);
        if (count < 0 && errno == EINTR && interruptions++ < 16) continue;
        if (count <= 0) break;
        done += static_cast<std::size_t>(count);
        interruptions = 0;
    }
    const bool written = done == bytes.size() && ::fsync(fd) == 0;
    const bool closed = ::close(fd) == 0;
#endif
    try {
        require(written && closed, "cannot flush temporary settings file");
        no_reparse(path);
        no_reparse(temporary);
        verify();
#ifdef _WIN32
        require(MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH),
                "cannot replace settings file");
#else
        fs::rename(temporary, path);
#endif
    } catch (...) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        throw;
    }
}
inline void atomic_ini(const fs::path &path,const Settings &values,const Settings *expected=nullptr) {
    replace_settings_file(path, serialize(values), [&] {
        if (expected && read_player(path) != *expected) throw Conflict{};
    });
}
enum class Language { unspecified, japanese, russian_opening };
inline Language language(std::string_view name) {
    if(name=="japanese")return Language::japanese;
    if(name=="ru-opening")return Language::russian_opening;
    return Language::unspecified;
}
enum class WallTextures { unavailable, original, installed };
inline WallTextures wall_textures(std::string_view name) {
    if (name == "original") return WallTextures::original;
    if (name == "installed") return WallTextures::installed;
    return WallTextures::unavailable;
}
enum class Soundtrack { unavailable, original, installed };
inline Soundtrack soundtrack(std::string_view name) {
    if (name == "original") return Soundtrack::original;
    if (name == "installed") return Soundtrack::installed;
    return Soundtrack::unavailable;
}
struct Video {
    int width=1920,height=1080,fps=60,cursor=0;
    bool fullscreen=false;
    int render_percent=default_render_percent;
    bool widescreen=false;
    int present_mode=-1,frame_latency=-1; // -1 preserves unknown keys; host startup supplies requested values
    int audio_mode=-1; // -1 leaves the audio mode untouched; 0 adaptive, 1 direct
    bool audio_device_known=false; // unknown snapshots preserve the saved exact name
    std::optional<std::string> texture_pack, music_pack; // persisted paths; nullopt leaves the current setting alone
    std::string audio_device; // requested next-start output, never a live callback handle
    int audio_background=-1,audio_buffer=-1; // unknown, else play/mute and requested frames
    Language language=Language::unspecified;
    WallTextures wall_textures=WallTextures::unavailable;
    Soundtrack soundtrack=Soundtrack::unavailable;
    bool operator==(const Video &) const = default;
};
// A mixed edit must be representable before it changes the live window.
// Validation alone does not need to construct and discard an INI overlay.
inline void validate_video(const Video &v) {
    require(v.width>0&&v.height>0&&v.fps>=0,"invalid video setting");
    require(std::find(render_percentages.begin(),render_percentages.end(),v.render_percent)!=render_percentages.end(),"invalid render percentage");
    require(v.cursor==0||v.cursor==100||v.cursor==150||v.cursor==200,"invalid cursor setting");
    require(v.present_mode>=-1&&v.present_mode<int(presentation_modes.size())&&v.frame_latency>=-1&&v.frame_latency<=8,"invalid presentation setting");
    require(v.audio_mode>=-1&&v.audio_mode<=1,"invalid audio mode");
    require(v.audio_background>=-1&&v.audio_background<=1,"invalid background audio");
    require(v.audio_buffer==-1||std::find(audio_buffers.begin(),audio_buffers.end(),v.audio_buffer)!=audio_buffers.end(),"invalid audio buffer");
    if(v.audio_device_known)valid_audio_device(v.audio_device);
    if(v.texture_pack)valid_ini_value(*v.texture_pack);
    if(v.music_pack)valid_ini_value(*v.music_pack);
}
inline Settings video_patch(const Video &v) {
    validate_video(v);
    Settings patch{{"profile","custom"},{"width",std::to_string(v.width)},{"height",std::to_string(v.height)},{"fullscreen",v.fullscreen?"1":"0"},{"fps_limit",std::to_string(v.fps)},{"cursor_scale",v.cursor?std::to_string(v.cursor):"auto"},{"widescreen",v.widescreen?"1":"0"}};
    patch["render_percent"]=std::to_string(v.render_percent);
    if(v.texture_pack)patch["textures"]=*v.texture_pack;
    if(v.music_pack)patch["music_pack"]=*v.music_pack;
    if(v.audio_device_known)patch["audio_device"]=v.audio_device;
    if(v.audio_background>=0)patch["background_audio"]=v.audio_background?"mute":"play";
    if(v.audio_buffer>=0)patch["audio_buffer"]=std::to_string(v.audio_buffer);
    if(v.audio_mode>=0)patch["audio_mode"]=v.audio_mode?"direct":"adaptive";
    if(v.present_mode>=0)patch["present_mode"]=presentation_modes[std::size_t(v.present_mode)];
    if(v.frame_latency>=0)patch["frame_latency"]=std::to_string(v.frame_latency);
    if(v.language!=Language::unspecified)
        patch["language"]=v.language==Language::russian_opening?"ru-opening":"japanese";
    if (v.wall_textures != WallTextures::unavailable)
        patch["wall_textures"] = v.wall_textures == WallTextures::installed ? "installed" : "original";
    if (v.soundtrack != Soundtrack::unavailable)
        patch["soundtrack"] = v.soundtrack == Soundtrack::installed ? "installed" : "original";
    return patch;
}
// Snapshot comparison prevents a menu opened earlier from replacing new settings.
inline Settings save_video(const fs::path &path,const Settings &expected,const Video &v,const Video *previous=nullptr) {
    auto next=read_player(path);if(next!=expected)throw Conflict{};
    auto patch=video_patch(v);
    // Preserve unrelated overrides and the named profile. Explicit client-size
    // edits are the exception: the launcher requires both axes and custom.
    if(previous) {
        const auto before=video_patch(*previous);
        const bool size_changed=v.width!=previous->width||v.height!=previous->height;
        for(auto it=patch.begin();it!=patch.end();) {
            const auto &[key,value]=*it;
            const bool size_key=key=="profile"||key=="width"||key=="height";
            const auto old=before.find(key);
            if(size_key?!size_changed:old!=before.end()&&old->second==value)it=patch.erase(it);
            else ++it;
        }
    }
    for(const auto &[k,value]:patch)next[k]=value;
    atomic_ini(path,next,&expected);return next;
}
}

#endif // AT1_PLAYER_SETTINGS_HPP
