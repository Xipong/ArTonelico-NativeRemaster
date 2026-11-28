"""Portable failure/ownership contract; all bytes here are synthetic."""
import os
from pathlib import Path
import subprocess
ROOT=Path(__file__).resolve().parents[3]

def test_tim1_owned_contract(tmp_path):
    source=r'''
#include "at1_tim1_owned.hpp"
#include <cassert>
#include <cstdlib>
bool fail=false;
void* operator new(std::size_t n){if(fail)throw std::bad_alloc{};if(auto p=std::malloc(n))return p;throw std::bad_alloc{};}
void operator delete(void*p)noexcept{std::free(p);}void operator delete(void*p,std::size_t)noexcept{std::free(p);}
using namespace at1::tim1_owned;
int main(){
 std::vector<std::uint8_t> file(66080);
 auto put=[&](unsigned p,unsigned value){for(unsigned i=0;i<4;++i)file[p+i]=std::uint8_t(value>>(8*i));};
 put(0,16);put(4,9);put(8,524);put(16,256|(1u<<16));put(532,65548);put(540,128|(256u<<16));
 for(unsigned i=0;i<256;++i){file[20+2*i]=std::uint8_t(i);file[21+2*i]=0x80;}
 for(unsigned i=544;i<file.size();++i)file[i]=std::uint8_t(i);
 Texture t;assert(prepare_b01(file,t));const auto saved=t;
 assert(t.palette[8]==0x8008&&t.gs_palette[16]==0x8008&&t.gs_palette[8]==0x8010);
 fail=true;assert(!prepare_b01(file,t));fail=false;
 assert(t.palette==saved.palette&&t.gs_palette==saved.gs_palette&&t.indices==saved.indices);
 std::vector<std::uint8_t> stream{7,8,9};const auto before=stream;
 fail=true;assert(!palette_transfer(t,0,stream));fail=false;assert(stream==before);
 assert(!palette_transfer(t,0x4000,stream)&&stream==before);
 Texture empty;assert(!palette_transfer(empty,0,stream)&&stream==before);
 assert(palette_transfer(t,0x3fff,stream)&&stream.size()==608);
 assert(stream[96+16*2]==8&&stream[97+16*2]==0x80);

 const auto previous=stream;fail=true;assert(!image_transfer(t,0,stream));fail=false;assert(stream==previous);
 assert(!image_transfer(t,0x4000,stream)&&stream==previous);
 assert(!image_transfer(empty,0,stream)&&stream==previous);
 assert(image_transfer(t,0,stream)&&stream.size()==65632);
 assert(std::equal(stream.begin()+96,stream.end(),t.indices.begin()));
 const auto transfer=stream;t.gs_palette.fill(0);t.indices.clear();file.clear();assert(stream==transfer);
 for(unsigned n:{0u,19u,532u,543u,66079u,66081u}){std::vector<std::uint8_t> bad(n);assert(!prepare_b01(bad,t));}
}
'''
    cpp=tmp_path/'contract.cpp';cpp.write_text(source);exe=tmp_path/'contract'
    subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
