#pragma once
#include "at1_player_settings.hpp"
#include <cerrno>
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
    require(read(path)==expected,"keys.ini changed externally; retry the edit");
    auto temporary=path;
#ifdef _WIN32
    temporary+=L".new-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64());
    at1_player_settings::no_reparse(temporary);
    HANDLE output=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    require(output!=INVALID_HANDLE_VALUE,"cannot create temporary keys.ini");
    bool written=bytes.size()<=MAXDWORD;
    DWORD count=0;
    if(written)written=WriteFile(output,bytes.data(),DWORD(bytes.size()),&count,nullptr)&&count==bytes.size()&&FlushFileBuffers(output);
    const bool closed=CloseHandle(output)!=0;
    try {
        require(written&&closed,"cannot flush temporary keys.ini");
        require(read(path)==expected,"keys.ini changed externally; retry the edit");
        at1_player_settings::no_reparse(temporary);
        require(MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0,"cannot replace keys.ini");
    } catch(...) {DeleteFileW(temporary.c_str());throw;}
#else
    std::string name=temporary.string()+".new-XXXXXX";
    std::vector<char> mutable_name(name.begin(),name.end());mutable_name.push_back(0);
    const int output=::mkstemp(mutable_name.data());
    require(output>=0,"cannot create temporary keys.ini");
    temporary=mutable_name.data();
    bool written=true;unsigned interruptions=0;
    for(std::size_t offset=0;offset<bytes.size();) {
        const auto count=::write(output,bytes.data()+offset,bytes.size()-offset);
        if(count<0&&errno==EINTR&&interruptions++<16)continue;
        if(count<=0){written=false;break;}
        offset+=std::size_t(count);interruptions=0;
    }
    written=written&&::fsync(output)==0;
    const bool closed=::close(output)==0;
    try {
        require(written&&closed,"cannot flush temporary keys.ini");
        require(read(path)==expected,"keys.ini changed externally; retry the edit");
        at1_player_settings::no_reparse(temporary);
        fs::rename(temporary,path);
    } catch(...) {std::error_code ignored;fs::remove(temporary,ignored);throw;}
#endif
}
inline void rewrite(const fs::path &path,const std::string &defaults,
                    const std::function<std::string(const std::string&)> &transform) {
    const auto expected=read(path);
    const auto bytes=transform(expected.exists?expected.bytes:defaults);
    commit(path,expected,bytes);
}
}
