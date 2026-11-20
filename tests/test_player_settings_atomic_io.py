"""Fault injection at the OS boundary of the production settings writer."""
from pathlib import Path
import subprocess

ROOT=Path(__file__).resolve().parents[1]

def test_atomic_settings_write_failures_preserve_original(tmp_path):
    header=(ROOT/'native/at1_player_settings.hpp').read_text()
    # Only the test copy changes system-call names. No fault hooks ship in runtime.
    for old,new in [('::write(', '::fixture_write('),('::fsync(', '::fixture_fsync('),('::close(', '::fixture_close('),('fs::rename(temporary,path)', '::fixture_rename(temporary,path)')]:
        header=header.replace(old,new)
    (tmp_path/'settings.hpp').write_text(header)
    source=r'''
#include <filesystem>
#include <fstream>
#include <cassert>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include <algorithm>
#include <string>
int mode=0,writes=0,closes=0;
ssize_t fixture_write(int fd,const void* p,size_t n){
 ++writes;
 if((mode==1&&writes==1)||mode==8){errno=EINTR;return -1;}
 if(mode==3&&writes>1){errno=EIO;return -1;}
 if(mode==4)return 0;
 return ::write(fd,p,(mode==2||mode==3)?std::min(n,size_t(3)):n);
}
int fixture_fsync(int fd){if(mode==5){errno=EIO;return -1;}return ::fsync(fd);}
int fixture_close(int fd){++closes;int result=::close(fd);if(mode==6){errno=EIO;return -1;}return result;}
void fixture_rename(const std::filesystem::path&a,const std::filesystem::path&b){
 if(mode==7)throw std::runtime_error("injected rename failure");std::filesystem::rename(a,b);
}
#include "settings.hpp"
std::string bytes(const std::filesystem::path&p){std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
int main(int argc,char**argv){assert(argc==2);namespace fs=std::filesystem;const fs::path dir=argv[1],p=dir/"player.ini";
 const std::string old="[launcher]\r\nwidth=1280\r\n";
 const at1_player_settings::Settings target{{"width","2560"},{"audio_device","USB DAC"}};
 for(bool existing:{false,true})for(mode=0;mode<=8;++mode){
  fs::remove(p);if(existing){std::ofstream out(p,std::ios::binary);out<<old;}
  writes=closes=0;bool failed=false;
  try{at1_player_settings::atomic_ini(p,target);}catch(const std::exception&){failed=true;}
  assert(failed==(mode>=3));assert(closes==1);
  if(failed){assert(fs::exists(p)==existing);if(existing)assert(bytes(p)==old);}
  else assert(bytes(p)==at1_player_settings::serialize(target));
  if(mode==8)assert(writes==17); // bounded repeated EINTR, not an infinite loop
  for(const auto &entry:fs::directory_iterator(dir))assert(entry.path().filename().string().find(".new-")==std::string::npos);
 }
}
'''
    cpp=tmp_path/'io.cpp';cpp.write_text(source)
    exe=tmp_path/'io'
    subprocess.run(['g++','-std=c++20','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',str(cpp),'-o',str(exe)],check=True)
    data=tmp_path/'data';data.mkdir()
    subprocess.run([str(exe),str(data)],check=True,timeout=10)


def test_late_external_edit_refuses_keep_and_restores_preview(tmp_path):
    header=(ROOT/'native/at1_player_settings.hpp').read_text()
    (tmp_path/'at1_player_settings.hpp').write_text(header.replace('::fsync(', '::fixture_fsync('))
    (tmp_path/'settings.hpp').write_text((ROOT/'upstream/runtime/host/settings.hpp').read_text())
    source=r'''
#include <filesystem>
#include <fstream>
#include <unistd.h>
#include <cassert>
std::filesystem::path path;
bool edit_during_flush=false;
std::string external;
int fixture_fsync(int fd){
    if(edit_during_flush){std::ofstream out(path,std::ios::binary);out<<external;}
    return ::fsync(fd);
}
#include "settings.hpp"
int main(int argc,char**argv){
    assert(argc==2);path=argv[1];
    for(bool retired:{false,true}) {
    edit_during_flush=false;host_settings::Session session;session.path=path;
    at1_player_settings::atomic_ini(path,at1_player_settings::video_patch(session.current));
    if(retired){std::ofstream out(path,std::ios::binary|std::ios::app);out<<"renderer=pcsx2\r\nscale=4\r\n";}
    external=retired?at1_player_settings::serialize(at1_player_settings::video_patch(session.current))+"renderer=pcsx2\r\nscale=5\r\n"
                    :"[launcher]\r\nfps_limit=165\r\nlanguage=japanese\r\n";
    session.edit();const auto expected=session.expected;session.draft.fps=120;
    int live=60;
    auto setter=[&](const host_settings::Video&v,std::string&){live=v.fps;return true;};
    assert(session.apply(100,setter)&&live==120);
    edit_during_flush=true;
    assert(!session.apply(101,setter));
    assert(!session.preview&&live==60&&session.current.fps==60);
    assert(session.note.find("Not saved: player settings changed externally")==0);
    assert(session.expected==expected);
    std::ifstream in(path,std::ios::binary);const std::string actual{std::istreambuf_iterator<char>(in),{}};
    assert(actual==external);
    for(const auto& entry:std::filesystem::directory_iterator(path.parent_path()))
        assert(entry.path().filename().string().find(".new-")==std::string::npos);
    }
}
'''
    cpp=tmp_path/'late.cpp';cpp.write_text(source);exe=tmp_path/'late'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all','-no-pie',str(cpp),'-o',str(exe)],check=True)
    data=tmp_path/'data';data.mkdir()
    subprocess.run([str(exe),str(data/'player.ini')],check=True,timeout=10)
