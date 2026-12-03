#pragma once
// Diagnostic export only, called after EE stops. Never overwrite an existing path.
#include <filesystem>
#include <stdexcept>
#include <string_view>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif
namespace ps2::host {
inline void write_music_capture_new(const std::filesystem::path &path,std::string_view bytes) {
    if(bytes.size()>4u*1024u*1024u)throw std::runtime_error("music capture exceeds bounded export limit");
#ifdef _WIN32
    const HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)throw std::runtime_error("cannot exclusively create music capture");
    DWORD written=0;
    const bool ok=WriteFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr)!=0 && written==bytes.size();
    CloseHandle(file);
#else
    const int file=::open(path.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(file<0)throw std::runtime_error("cannot exclusively create music capture");
    std::size_t written=0;bool ok=true;
    while(written<bytes.size()) {
        const auto count=::write(file,bytes.data()+written,bytes.size()-written);
        if(count<0 && errno==EINTR)continue;
        if(count<=0){ok=false;break;}
        written+=static_cast<std::size_t>(count);
    }
    if(::close(file)!=0)ok=false;
#endif
    if(!ok)throw std::runtime_error("incomplete music capture export (partial diagnostic file retained)");
}
}
