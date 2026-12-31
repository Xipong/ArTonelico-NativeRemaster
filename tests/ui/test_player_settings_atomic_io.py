"""Fault injection at the OS boundary of the production settings writer."""
from pathlib import Path
import subprocess

ROOT=Path(__file__).resolve().parents[2]

def test_atomic_settings_write_failures_preserve_original(tmp_path):
    source=r'''
#include <filesystem>
#include <fstream>
#include <cassert>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include <algorithm>
#include <string>
extern "C" ssize_t __real_write(int,const void *,size_t);
extern "C" int __real_fsync(int);
extern "C" int __real_close(int);
int mode=0,writes=0;
extern "C" ssize_t __wrap_write(int fd,const void* p,size_t n){
 ++writes;
 if((mode==1&&writes==1)||mode==7){errno=EINTR;return -1;}
 if(mode==3&&writes>1){errno=EIO;return -1;}
 if(mode==4)return 0;
 return __real_write(fd,p,(mode==2||mode==3)?std::min(n,size_t(3)):n);
}
extern "C" int __wrap_fsync(int fd){if(mode==5){errno=EIO;return -1;}return __real_fsync(fd);}
extern "C" int __wrap_close(int fd){int result=__real_close(fd);if(mode==6){errno=EIO;return -1;}return result;}
#include "at1_player_settings.hpp"
std::string bytes(const std::filesystem::path&p){std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
int main(int argc,char**argv){assert(argc==2);namespace fs=std::filesystem;const fs::path dir=argv[1],p=dir/"player.ini";
 const std::string old="[launcher]\r\nwidth=1280\r\n";
 const at1_player_settings::Settings target{{"width","2560"},{"audio_device","USB DAC"}};
 for(bool existing:{false,true})for(mode=0;mode<=7;++mode){
  fs::remove(p);if(existing){std::ofstream out(p,std::ios::binary);out<<old;}
  writes=0;bool failed=false;
  try{at1_player_settings::atomic_ini(p,target);}catch(const std::exception&){failed=true;}
  assert(failed==(mode>=3));
  if(failed){assert(fs::exists(p)==existing);if(existing)assert(bytes(p)==old);}
  else assert(bytes(p)==at1_player_settings::serialize(target));
  for(const auto &entry:fs::directory_iterator(dir))assert(entry.path()==p);
 }
 // An abandoned sibling from a crashed process must not block a later save.
 const auto stale=fs::path(p.string()+".new-"+std::to_string(getpid()));
 {std::ofstream out(stale,std::ios::binary);out<<"abandoned";}
 mode=0;at1_player_settings::atomic_ini(p,target);
 assert(bytes(p)==at1_player_settings::serialize(target));
 assert(bytes(stale)=="abandoned");
 for(const auto &entry:fs::directory_iterator(dir))assert(entry.path()==p||entry.path()==stale);
}
'''
    cpp=tmp_path/'io.cpp';cpp.write_text(source)
    exe=tmp_path/'io'
    subprocess.run(['g++','-std=c++20','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),
                    '-I'+str(ROOT/'upstream/runtime/core/runtime/include'),'-Wl,--wrap=write,--wrap=fsync,--wrap=close',str(cpp),'-o',str(exe)],check=True)
    data=tmp_path/'data';data.mkdir()
    subprocess.run([str(exe),str(data)],check=True,timeout=10)


def test_late_external_edit_refuses_keep_and_restores_preview(tmp_path):
    source=r'''
#include <filesystem>
#include <fstream>
#include <unistd.h>
#include <cassert>
std::filesystem::path path;
extern "C" int __real_fsync(int);
bool edit_during_flush=false;
std::string external;
extern "C" int __wrap_fsync(int fd){
    if(edit_during_flush){std::ofstream out(path,std::ios::binary);out<<external;}
    return __real_fsync(fd);
}
#include "settings.hpp"
int main(int argc,char**argv){
    assert(argc==2);path=argv[1];
    for(bool retired:{false,true}) {
    edit_during_flush=false;host_settings::Session session;session.path=path;
    at1_player_settings::atomic_ini(path,at1_player_settings::video_patch(session.current));
    if(retired){std::ofstream out(path,std::ios::binary|std::ios::app);out<<"renderer=pcsx2\r\nscale=4\r\n";}
    if(retired){
        bool refused=false;try{session.edit();}catch(const std::exception&){refused=true;}
        assert(refused);
        std::ifstream input(path,std::ios::binary);
        const std::string original{std::istreambuf_iterator<char>(input),{}};
        assert(original.ends_with("renderer=pcsx2\r\nscale=4\r\n"));
        continue;
    }
    external="[launcher]\r\nfps_limit=165\r\nlanguage=japanese\r\n";
    session.edit();const auto expected=session.expected;session.draft.fps=120;
    int live=60;
    auto setter=[&](const host_settings::Video&v,std::string&){live=v.fps;return true;};
    assert(session.apply(100,setter)&&live==120);
    edit_during_flush=true;
    assert(!session.apply(101,setter));
    assert(!session.preview&&live==60&&session.current.fps==60);
    assert(session.note.code==at1::settings::StatusCode::save_conflict);
    assert(session.expected==expected);
    std::ifstream in(path,std::ios::binary);const std::string actual{std::istreambuf_iterator<char>(in),{}};
    assert(actual==external);
    for(const auto& entry:std::filesystem::directory_iterator(path.parent_path()))
        assert(entry.path()==path);
    }
}
'''
    cpp=tmp_path/'late.cpp';cpp.write_text(source);exe=tmp_path/'late'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),
                    '-I'+str(ROOT/'upstream/runtime/core/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'), '-I'+str(ROOT/'upstream/runtime/core/host'),'-Wl,--wrap=fsync',str(cpp),'-o',str(exe)],check=True)
    data=tmp_path/'data';data.mkdir()
    subprocess.run([str(exe),str(data/'player.ini')],check=True,timeout=10)
