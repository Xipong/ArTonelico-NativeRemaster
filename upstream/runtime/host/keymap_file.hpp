#pragma once
#include "at1_player_settings.hpp"
#include <functional>
#include <cstdio>
#include <memory>

namespace keymap_file {
namespace fs=std::filesystem;
using at1_player_settings::require;
struct Snapshot {
    bool exists=false;
    std::string bytes;
    bool operator==(const Snapshot&) const = default;
};
inline Snapshot read(const fs::path &path) {
    at1_player_settings::no_reparse(path);
    std::error_code error;
    const bool exists=fs::exists(path,error);
    require(!error,"cannot inspect keys.ini");
    if(!exists)return {};
    require(fs::is_regular_file(path),"keys.ini is not a regular file");
#ifdef _WIN32
    std::FILE *raw=::_wfopen(path.c_str(),L"rb");
#else
    std::FILE *raw=std::fopen(path.c_str(),"rb");
#endif
    require(raw!=nullptr,"cannot read keys.ini");
    const auto close=[](std::FILE *handle){std::fclose(handle);};
    std::unique_ptr<std::FILE,decltype(close)> file(raw,close);
    std::string bytes;char buffer[4096];
    for(;;){
        const auto count=std::fread(buffer,1,sizeof buffer,file.get());
        bytes.append(buffer,count);
        if(count<sizeof buffer)break;
    }
    const bool complete=std::ferror(file.get())==0;
    const bool closed=std::fclose(file.release())==0;
    require(complete&&closed,"cannot finish reading keys.ini");
    return {true,std::move(bytes)};
}
// Same-directory replace, never truncate the original. Compare again immediately
// before replacement to refuse already observed external edits. This is not a
// cross-process filesystem CAS against an uncooperative simultaneous writer.
inline void commit(const fs::path &path,const Snapshot &expected,const std::string &bytes) {
    auto verify = [&] { require(read(path) == expected, "keys.ini changed externally; retry the edit"); };
    verify();
    if (expected.exists && bytes == expected.bytes) return;
    at1_player_settings::replace_settings_file(path, bytes, verify);
}
inline void rewrite(const fs::path &path,const std::string &defaults,
                    const std::function<std::string(const std::string&)> &transform) {
    const auto expected=read(path);
    const auto bytes=transform(expected.exists?expected.bytes:defaults);
    commit(path,expected,bytes);
}
}
