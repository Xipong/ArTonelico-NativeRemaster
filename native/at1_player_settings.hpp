#pragma once
#ifndef AT1_PLAYER_SETTINGS_HPP
#define AT1_PLAYER_SETTINGS_HPP
// Canonical UTF-8 [launcher] overlay shared by the native entrypoint and in-game menu.
// Staged byte-for-byte as host/at1_player_settings.hpp; no second schema/reader.
#include <algorithm>
#include <cstdint>
#include <cerrno>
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
// Shared suggestions for every settings UI. Custom nonnegative rates remain
// valid; 0 removes only the presentation cap, never the game/audio limiter.
inline const std::vector<std::string> presentation_modes{"auto","fifo","mailbox","immediate","relaxed"};
inline const std::vector<int> audio_buffers{256,512,1024,2048};
inline const std::vector<int> presentation_rates{30, 60, 90, 120, 144, 165, 200, 240, 0};
inline const std::vector<int> interpolation_rates{0,120,144,165,200,240};
inline constexpr int default_render_percent=100;
inline const std::vector<int> render_percentages{50,75,100,125,150,200};
template<class Char> inline int parse_render_percent(std::basic_string_view<Char> text) {
    if(text.empty()||text.size()>3||text.front()==Char('0'))return 0;
    int value=0;
    for(const auto ch:text){if(ch<Char('0')||ch>Char('9'))return 0;value=value*10+int(ch-Char('0'));}
    return std::find(render_percentages.begin(),render_percentages.end(),value)!=render_percentages.end()?value:0;
}
inline void require(bool ok, const std::string &why) { if (!ok) throw std::runtime_error(why); }
inline bool valid_interpolation_hz(int value) {
    return std::find(interpolation_rates.begin(),interpolation_rates.end(),value)!=interpolation_rates.end();
}
inline constexpr auto interpolation_hz_error = "interpolation_hz must be 0, 120, 144, 165, 200, or 240";
inline int parse_interpolation_hz(std::string_view text) {
    require(!text.empty() && text.size()<=3 && (text.size()==1 || text.front()!='0'),interpolation_hz_error);
    int value=0;
    for (const char c:text) {
        require(c>='0' && c<='9',interpolation_hz_error);
        value=value*10+(c-'0');
    }
    require(valid_interpolation_hz(value),interpolation_hz_error);
    return value;
}
inline const std::set<std::string> player_keys{"game_data","textures","music_pack","resource_pack","audio_mode","master_volume","audio_device","background_audio","audio_buffer","profile","width","height","render_percent","widescreen","fullscreen","language","wall_textures","soundtrack","fps_limit","interpolation_hz","present_mode","frame_latency","cursor_scale","no_limit"};
inline const std::set<std::string> ini_keys{"textures","music_pack","resource_pack","audio_mode","master_volume","audio_device","background_audio","audio_buffer","profile","width","height","render_percent","fullscreen","user_data","language","wall_textures","soundtrack","text_package","ui_text_package","text_edits","battle_text","native_labels_package","native_battle_names","native_battle_commands","text_mode","text_font_profile","text_proportional","widescreen","skip_opening","game_data","cursor_scale","fps_limit","interpolation_hz","present_mode","frame_latency","no_limit"};
// Read old video choices without making them executable or writable settings.
// Keep them in the read snapshot so even a concurrent edit to a retired value
// prevents Keep from overwriting the file. Launch and an explicit successful
// save discard them; merely opening/cancelling the menu never edits the INI.
inline bool retired_video_key(std::string_view key) { return key=="renderer"||key=="scale"; }
inline void valid_retired_video_setting(std::string_view key,std::string_view value) {
    if(key=="renderer") {
        require(value=="native"||value=="pcsx2","invalid retired renderer setting; expected native or pcsx2");
    } else if(key=="scale") {
        unsigned scale=0;
        require(!value.empty(),"invalid retired scale setting; expected 1..6");
        for(const char ch:value) {
            require(ch>='0'&&ch<='9',"invalid retired scale setting; expected 1..6");
            scale=scale*10+unsigned(ch-'0');
            require(scale<=6,"invalid retired scale setting; expected 1..6");
        }
        require(scale>=1,"invalid retired scale setting; expected 1..6");
    }
}
inline Settings native_video_settings(Settings values) {
    // The old multiplier described 640x448 GS rendering. There is no universal
    // conversion to a percentage of an arbitrary output size. Leave an explicit
    // render_percent intact; otherwise the native default remains 100 percent.
    values.erase("renderer");values.erase("scale");return values;
}
inline void valid_utf8(const std::string &s);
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
    unsigned percent=0;
    require(!volume.empty()&&volume.size()<=3,"master_volume must be 0..100");
    for(const auto ch:volume){require(ch>=Char('0')&&ch<=Char('9'),"master_volume must be 0..100");percent=percent*10+unsigned(ch-Char('0'));}
    require(percent<=100,"master_volume must be 0..100");
    valid_audio_device(device);
    require(background==text("play")||background==text("mute"),"background_audio must be play or mute");
    require(buffer==text("256")||buffer==text("512")||buffer==text("1024")||buffer==text("2048"),"audio_buffer must be 256, 512, 1024 or 2048 frames");
    return {{text("PS2_MASTER_VOLUME"),volume},{text("PS2_AUDIO_BACKGROUND"),background},{text("PS2_AUDIO_BUFFER"),buffer},{text("PS2_AUDIO_DEVICE"),device}};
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
    require(latency.size()==1&&latency[0]>=Char('0')&&latency[0]<=Char('8'),"frame_latency must be 0..8 (0 = auto)");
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
inline void valid_utf8(const std::string &s) {
    for(std::size_t i=0;i<s.size();) {
        const auto c=static_cast<unsigned char>(s[i++]);
        require(c!=0,"NUL in INI");
        if(c<128)continue;
        unsigned count=0; std::uint32_t cp=0,minimum=0;
        if(c>=0xc2&&c<=0xdf){count=1;cp=c&31;minimum=0x80;}
        else if(c>=0xe0&&c<=0xef){count=2;cp=c&15;minimum=0x800;}
        else if(c>=0xf0&&c<=0xf4){count=3;cp=c&7;minimum=0x10000;}
        else require(false,"INI must be valid UTF-8 (optional UTF-8 BOM)");
        require(i+count<=s.size(),"INI must be valid UTF-8 (optional UTF-8 BOM)");
        while(count--){const auto b=static_cast<unsigned char>(s[i++]);require((b&0xc0)==0x80,"INI must be valid UTF-8 (optional UTF-8 BOM)");cp=(cp<<6)|(b&63);}
        require(cp>=minimum&&cp<=0x10ffff&&!(cp>=0xd800&&cp<=0xdfff),"INI must be valid UTF-8 (optional UTF-8 BOM)");
    }
}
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
        // A retired source is input-only. Keep an empty placeholder until EOF
        // to detect duplicates, never as a setting available for launch/save.
        if(key=="iso")require(value.empty(),"iso= is retired; remove it and use game-data beside the launcher or --game-data DIR");
        require((key=="iso"||ini_keys.count(key)||retired_video_key(key))&&result.emplace(key,value).second,"unknown/duplicate INI key: "+key);
        if(retired_video_key(key))valid_retired_video_setting(key,value);
        if(key=="interpolation_hz")(void)parse_interpolation_hz(value);
    }
    result.erase("iso");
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
    auto s=read(path);for(const auto &[key,value]:s){(void)value;require(player_keys.count(key)||retired_video_key(key),"unsupported player setting: "+key);}return s;
}
inline std::string serialize(const Settings &values) {
    std::string bytes="[launcher]\r\n";
    for(const auto &[key,value]:values){require(ini_keys.count(key)&&key.find_first_of("\r\n=")==std::string::npos&&value.find_first_of("\r\n\0",0,3)==std::string::npos&&value==trim(value),"invalid persisted setting");valid_utf8(value);bytes+=key+'='+value+"\r\n";}
    require(bytes.size()<=65536,"INI exceeds 64 KiB");return bytes;
}
inline void atomic_ini(const fs::path &path,const Settings &values,const Settings *expected=nullptr) {
    no_reparse(path);require(!fs::is_directory(path),"settings destination is a directory");
    fs::create_directories(path.parent_path());no_reparse(path);
    const auto bytes=serialize(values);
#ifdef _WIN32
    auto temporary=path;temporary+=L".new-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64());
    require(temporary.native().size()<=240,"settings temporary path overflow");no_reparse(temporary);
    HANDLE out=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    require(out!=INVALID_HANDLE_VALUE,"cannot create atomic settings file");
    DWORD done=0;const bool written=WriteFile(out,bytes.data(),DWORD(bytes.size()),&done,nullptr)&&done==bytes.size()&&FlushFileBuffers(out);const bool closed=CloseHandle(out)!=0;
    try{require(written,"cannot flush settings file");require(closed,"cannot close settings file");no_reparse(path);no_reparse(temporary);if(expected)require(read_player(path)==*expected,"player settings changed externally; reopen the menu");require(MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH),"cannot commit settings file");}catch(...){DeleteFileW(temporary.c_str());throw;}
#else
    auto temporary=path;temporary+=".new-"+std::to_string(getpid());no_reparse(temporary);
    int fd=::open(temporary.c_str(),O_CREAT|O_EXCL|O_WRONLY,0600);require(fd>=0,"cannot create atomic settings file");
    std::size_t done=0;unsigned interruptions=0;bool written=true;
    while(done<bytes.size()){
        const auto count=::write(fd,bytes.data()+done,bytes.size()-done);
        if(count<0&&errno==EINTR&&interruptions++<16)continue;
        if(count<=0){written=false;break;}
        done+=static_cast<std::size_t>(count);interruptions=0;
    }
    written=written&&::fsync(fd)==0;
    // Do not retry close: on Linux an interrupted/failed close may already
    // have released the descriptor. A reported failure must prevent commit.
    const bool closed=::close(fd)==0;
    try{require(written,"cannot flush settings file");require(closed,"cannot close settings file");no_reparse(path);if(expected)require(read_player(path)==*expected,"player settings changed externally; reopen the menu");fs::rename(temporary,path);}catch(...){std::error_code ignored;fs::remove(temporary,ignored);throw;}
#endif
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
    int interpolation_hz=0;
    bool widescreen=false;
    int present_mode=-1,frame_latency=-1; // -1 preserves unknown keys; host startup supplies requested values
    int master_volume=-1; // -1 preserves unknown saved setting; 0..100 output-only gain
    int audio_mode=-1; // -1 preserves unknown legacy setting; 0 adaptive, 1 direct
    bool audio_device_known=false; // unknown snapshots preserve the saved exact name
    std::optional<std::string> texture_pack, music_pack; // persisted paths; nullopt leaves the current setting alone
    std::string audio_device; // requested next-start output, never a live callback handle
    int audio_background=-1,audio_buffer=-1; // unknown, else play/mute and requested frames
    Language language=Language::unspecified;
    WallTextures wall_textures=WallTextures::unavailable;
    Soundtrack soundtrack=Soundtrack::unavailable;
    bool operator==(const Video &) const = default;
};
inline Settings video_patch(const Video &v) {
    require(v.width>0&&v.height>0&&v.fps>=0,"invalid video setting");
    require(valid_interpolation_hz(v.interpolation_hz),interpolation_hz_error);
    require(std::find(render_percentages.begin(),render_percentages.end(),v.render_percent)!=render_percentages.end(),"invalid render percentage");
    require(v.cursor==0||v.cursor==100||v.cursor==150||v.cursor==200,"invalid cursor setting");
    require(v.present_mode>=-1&&v.present_mode<int(presentation_modes.size())&&v.frame_latency>=-1&&v.frame_latency<=8,"invalid presentation setting");
    require(v.master_volume>=-1&&v.master_volume<=100,"invalid master volume");
    require(v.audio_mode>=-1&&v.audio_mode<=1,"invalid audio mode");
    require(v.audio_background>=-1&&v.audio_background<=1,"invalid background audio");
    require(v.audio_buffer==-1||std::find(audio_buffers.begin(),audio_buffers.end(),v.audio_buffer)!=audio_buffers.end(),"invalid audio buffer");
    Settings patch{{"profile","custom"},{"width",std::to_string(v.width)},{"height",std::to_string(v.height)},{"fullscreen",v.fullscreen?"1":"0"},{"fps_limit",std::to_string(v.fps)},{"cursor_scale",v.cursor?std::to_string(v.cursor):"auto"},{"widescreen",v.widescreen?"1":"0"}};
    patch["render_percent"]=std::to_string(v.render_percent);
    patch["interpolation_hz"]=std::to_string(v.interpolation_hz);
    if(v.texture_pack)patch["textures"]=*v.texture_pack;
    if(v.music_pack)patch["music_pack"]=*v.music_pack;
    if(v.audio_device_known){valid_audio_device(v.audio_device);patch["audio_device"]=v.audio_device;}
    if(v.audio_background>=0)patch["background_audio"]=v.audio_background?"mute":"play";
    if(v.audio_buffer>=0)patch["audio_buffer"]=std::to_string(v.audio_buffer);
    if(v.master_volume>=0)patch["master_volume"]=std::to_string(v.master_volume);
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
    auto next=read_player(path);require(next==expected,"player settings changed externally; reopen the menu");
    next=native_video_settings(std::move(next));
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
