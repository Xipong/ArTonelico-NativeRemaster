from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def test_atomic_key_file_failures_and_conflicts(tmp_path):
    # Instrument only OS operations, retaining the production transaction code.
    header=(ROOT/'upstream/runtime/host/keymap_file.hpp').read_text()
    header=header.replace('::write(output,','fault_write(output,').replace('::fsync(output)','fault_fsync(output)')
    header=header.replace('fs::rename(temporary,path);','fault_rename(temporary,path);').replace('::close(output)','fault_close(output)')
    header=header.replace('std::fread(buffer,','fault_fread(buffer,').replace('std::ferror(file.get())','fault_ferror(file.get())')
    (tmp_path/'instrumented.hpp').write_text(header)
    source=tmp_path/'atomic.cpp'
    source.write_text(r'''
#include "at1_player_settings.hpp"
#include <cassert>
#include <cerrno>
#include <sys/resource.h>
int write_fault=0;bool sync_fault=false,rename_fault=false,close_fault=false,sync_edit=false,read_fault=false;
std::filesystem::path external_path;
size_t fault_fread(void *bytes,size_t width,size_t count,std::FILE *file){
    return std::fread(bytes,width,read_fault?std::min(count,size_t(4)):count,file);
}
int fault_ferror(std::FILE *file){return read_fault?1:std::ferror(file);}

ssize_t fault_write(int fd,const void *bytes,size_t count){
    if(write_fault==1){errno=ENOSPC;return -1;}
    if(write_fault==2){write_fault=0;errno=EINTR;return -1;}
    if(write_fault==3){errno=EINTR;return -1;}
    return ::write(fd,bytes,std::min(count,size_t(3))); // exercise short writes
}
int fault_fsync(int fd){if(sync_fault){errno=EIO;return -1;}if(sync_edit){std::ofstream out(external_path);out<<"late external edit";}return ::fsync(fd);}
int fault_close(int fd){const int result=::close(fd);if(close_fault){errno=EIO;return -1;}return result;}
void fault_rename(const std::filesystem::path &a,const std::filesystem::path &b){
    if(rename_fault)throw std::runtime_error("injected rename failure");
    std::filesystem::rename(a,b);
}
#include "instrumented.hpp"
int main(int argc,char **argv){
    assert(argc==2);const auto root=std::filesystem::path(argv[1]);
    const auto path=root/"keys.ini";
    const std::string original="; comment preserved\r\ncross=Enter\r\nlook=2\r\n";
    auto put=[&](const std::string &text){std::ofstream file(path,std::ios::binary);file<<text;};
    put(original);
    const auto change=[](const std::string &s){auto result=s;result.replace(result.find("Enter"),5,"Space");return result;};
    auto unchanged=[&](){assert(keymap_file::read(path).bytes==original);for(auto &entry:std::filesystem::directory_iterator(root))assert(entry.path().filename()=="keys.ini");};
    auto failed=[&](){bool caught=false;try{keymap_file::rewrite(path,"DEFAULT",change);}catch(const std::exception&){caught=true;}assert(caught);unchanged();};
    read_fault=true;bool partial_read_failed=false;
    try{keymap_file::rewrite(path,"DEFAULT",change);}catch(const std::exception&){partial_read_failed=true;}
    read_fault=false;assert(partial_read_failed);unchanged();
    write_fault=1;failed();write_fault=0;
    sync_fault=true;failed();sync_fault=false;
    rename_fault=true;failed();rename_fault=false;
    close_fault=true;failed();close_fault=false;
    write_fault=3;failed();write_fault=0; // persistent interruption must not hang
    write_fault=2;keymap_file::rewrite(path,"DEFAULT",change);
    assert(keymap_file::read(path).bytes=="; comment preserved\r\ncross=Space\r\nlook=2\r\n");
    put(original);bool conflict=false;
    try{keymap_file::rewrite(path,"DEFAULT",[&](const std::string &s){put("external edit");return change(s);});}
    catch(const std::exception&){conflict=true;}
    assert(conflict&&keymap_file::read(path).bytes=="external edit");
    put(original);external_path=path;sync_edit=true;conflict=false;
    try{keymap_file::rewrite(path,"DEFAULT",change);}catch(const std::exception&){conflict=true;}
    sync_edit=false;assert(conflict&&keymap_file::read(path).bytes=="late external edit");
    for(auto &entry:std::filesystem::directory_iterator(root))assert(entry.path().filename()=="keys.ini");
    // An actual read/open failure must not turn an existing file into defaults.
    put(original);rlimit previous{};assert(getrlimit(RLIMIT_NOFILE,&previous)==0);
    auto limited=previous;limited.rlim_cur=3;assert(setrlimit(RLIMIT_NOFILE,&limited)==0);
    bool read_failed=false;try{keymap_file::rewrite(path,"DEFAULT",change);}catch(const std::exception&){read_failed=true;}
    assert(setrlimit(RLIMIT_NOFILE,&previous)==0);assert(read_failed);unchanged();
    std::filesystem::remove(path);keymap_file::rewrite(path,"new defaults",[](const auto&s){return s;});
    assert(keymap_file::read(path).bytes=="new defaults");
    std::filesystem::remove(path);std::filesystem::create_directory(path);
    bool invalid=false;try{keymap_file::rewrite(path,"DEFAULT",[](const auto&s){return s;});}catch(const std::exception&){invalid=true;}
    assert(invalid&&std::filesystem::is_directory(path));
}
''')
    exe=tmp_path/'atomic'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined',
                    '-fno-sanitize-recover=all','-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'native'),str(source),'-o',str(exe)],check=True)
    folder=tmp_path/'data';folder.mkdir()
    subprocess.run([str(exe),str(folder)],check=True,timeout=10)
