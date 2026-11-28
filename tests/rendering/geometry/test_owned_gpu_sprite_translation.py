import os
from pathlib import Path
import subprocess
ROOT=Path(__file__).resolve().parents[3]

def test_owned_gpu_sprite_translation(tmp_path):
    source=r'''
#include "at1_owned_gpu_sprite_translation.hpp"
#include <cassert>
#include <cstdlib>
#include <limits>
bool fail=false;
void*operator new(std::size_t n){if(fail)throw std::bad_alloc{};if(void*p=std::malloc(n))return p;throw std::bad_alloc{};}
void operator delete(void*p)noexcept{std::free(p);}void operator delete(void*p,std::size_t)noexcept{std::free(p);}
using namespace at1::owned_gpu_sprite_translation;
using Words=std::vector<std::uint32_t>;
void put(Words&v,unsigned i,float f){std::memcpy(v.data()+i,&f,4);}
Words make(float x){Words v(13*28);for(unsigned p=0;p<v.size();p+=28){v[p+1]=1;v[p+2]=unsigned(std::ceil(x))|(100u<<16);v[p+3]=unsigned(std::ceil(x+20)-1)|(129u<<16);put(v,p+4,x);put(v,p+5,100);put(v,p+6,20);put(v,p+7,30);}return v;}
int main(){auto a=make(100),b=make(102);Words out{9,8};assert(interpolate(a,b,50,100,out)&&out==make(101));assert(interpolate(a,b,25,100,out)&&out==make(100.5f));assert(interpolate(b,a,25,100,out)&&out==make(101.5f));
 assert(interpolate(a,b,0,100,out)&&out==a);assert(interpolate(a,b,100,100,out)&&out==b);
 const auto kept=out;assert(!interpolate(a,b,101,100,out)&&out==kept);assert(!interpolate(a,b,0,0,out)&&out==kept);
 for(unsigned fault=0;fault<12;++fault){auto bad=b;switch(fault){case 0:bad[1]=0;break;case 1:bad[1]|=256;break;case 2:bad[12]^=1;break;case 3:bad[2]^=1;break;case 4:put(bad,4,std::numeric_limits<float>::infinity());break;case 5:put(bad,6,0);break;case 6:bad.pop_back();break;case 7:bad=make(108);break;case 8:put(bad,4,102.01f);break;case 9:bad=make(639);break;case 10:put(bad,32,103);bad[30]+=1;bad[31]+=1;break;case 11:put(bad,5,std::numeric_limits<float>::quiet_NaN());break;}
 assert(!interpolate(a,bad,50,100,out)&&out==kept);}
 fail=true;assert(!interpolate(a,b,50,100,out));fail=false;assert(out==kept);
}
'''
    cpp=tmp_path/'test.cpp';cpp.write_text(source);exe=tmp_path/'test'
    subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
