"""Exclusive bounded diagnostic output; no music/retail fixtures."""
from pathlib import Path
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
class MusicCaptureFile(unittest.TestCase):
    def test_exclusive_output(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp=Path(tmp);source=tmp/'test.cpp';exe=tmp/'test'
            source.write_text(r'''
#include "music_capture_file.hpp"
#include <cassert>
#include <fstream>
#include <string>
int main(int argc,char**argv){assert(argc==2);std::filesystem::path p=argv[1];
 ps2::host::write_music_capture_new(p,"scalar metadata\n");
 try{ps2::host::write_music_capture_new(p,"overwrite");assert(false);}catch(const std::runtime_error&){}
 std::ifstream in(p);std::string text;std::getline(in,text);assert(text=="scalar metadata");
 ps2::host::write_music_capture_new(p.string()+".full",std::string(4*1024*1024,'x'));
 assert(std::filesystem::file_size(p.string()+".full")==4*1024*1024);
 try{ps2::host::write_music_capture_new(p.string()+".large",std::string(4*1024*1024+1,'x'));assert(false);}catch(const std::runtime_error&){}
 assert(!std::filesystem::exists(p.string()+".large"));
#ifndef _WIN32
 std::filesystem::create_symlink(p,p.string()+".link");
 try{ps2::host::write_music_capture_new(p.string()+".link","overwrite");assert(false);}catch(const std::runtime_error&){}
#endif
}
''')
            subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all',
                '-I'+str(ROOT/'upstream/runtime/host'),str(source),'-o',str(exe)],check=True)
            subprocess.run([str(exe),str(tmp/'capture.json')],check=True)
if __name__=='__main__':unittest.main()
