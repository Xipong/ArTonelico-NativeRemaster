from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def test_atomic_key_file_failures_and_conflicts(tmp_path):
    source=tmp_path/'atomic.cpp'
    source.write_text(r'''
#include "keymap_file.hpp"
#include <cassert>
#include <csignal>
#include <fstream>
#include <sys/resource.h>
int main(int argc,char **argv){
    assert(argc==2);const auto root=std::filesystem::path(argv[1]);
    const auto path=root/"keys.ini";
    const std::string original="; comment preserved\r\ncross=Enter\r\nlook=2\r\n";
    auto put=[&](const std::string &text){std::ofstream file(path,std::ios::binary);file<<text;};
    put(original);
    const auto change=[](const std::string &s){auto result=s;result.replace(result.find("Enter"),5,"Space");return result;};
    auto unchanged=[&](){assert(keymap_file::read(path).bytes==original);for(auto &entry:std::filesystem::directory_iterator(root))assert(entry.path().filename()=="keys.ini");};
    // A real partial write to a size-limited file must not truncate keys.ini.
    rlimit size_limit{};
    assert(getrlimit(RLIMIT_FSIZE, &size_limit)==0);
    auto limited_size=size_limit;
    limited_size.rlim_cur=4;
    assert(std::signal(SIGXFSZ, SIG_IGN)!=SIG_ERR);
    assert(setrlimit(RLIMIT_FSIZE,&limited_size)==0);
    bool full=false;
    try{keymap_file::rewrite(path,"DEFAULT",change);}catch(const std::exception&){full=true;}
    assert(setrlimit(RLIMIT_FSIZE,&size_limit)==0);
    assert(full);
    unchanged();
    keymap_file::rewrite(path,"DEFAULT",change);
    assert(keymap_file::read(path).bytes=="; comment preserved\r\ncross=Space\r\nlook=2\r\n");
    put(original);bool conflict=false;
    try{keymap_file::rewrite(path,"DEFAULT",[&](const std::string &s){put("external edit");return change(s);});}
    catch(const std::exception&){conflict=true;}
    assert(conflict&&keymap_file::read(path).bytes=="external edit");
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
                    '-fno-sanitize-recover=all','-I'+str(ROOT/'upstream/runtime/host'), '-I'+str(ROOT/'upstream/runtime/core/host'),'-I'+str(ROOT/'native'),
                    '-I'+str(ROOT/'upstream/runtime/core/runtime/include'),str(source),'-o',str(exe)],check=True)
    folder=tmp_path/'data';folder.mkdir()
    subprocess.run([str(exe),str(folder)],check=True,timeout=10)
