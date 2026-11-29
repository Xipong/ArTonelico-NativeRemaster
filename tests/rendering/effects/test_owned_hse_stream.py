"""Portable contract/failure test. Synthetic records are not retail assets."""
import os
from pathlib import Path
import subprocess

ROOT=Path(__file__).resolve().parents[3]

def test_owned_hse_stream_contract(tmp_path):
    source=r'''
#include "at1_owned_hse_stream.hpp"
#include <cassert>
#include <cstdlib>
bool fail=false;
void* operator new(std::size_t n){if(fail)throw std::bad_alloc{};if(auto p=std::malloc(n))return p;throw std::bad_alloc{};}
void operator delete(void*p)noexcept{std::free(p);}void operator delete(void*p,std::size_t)noexcept{std::free(p);}
using namespace at1::owned_hse_stream;
Frame make(unsigned x,unsigned tick,unsigned time,unsigned ack){
 Frame f{{1,1,1,0x10000,0x126328,0,0,0},tick,time,ack,Bytes(13*112)};
 for(unsigned p=0;p<f.bytes.size();p+=112){auto put=[&](unsigned off,auto value){std::memcpy(f.bytes.data()+p+off,&value,sizeof value);};
 put(0,0x60bb400000008001ull);put(8,0xffffffffff434316ull);put(64,x);put(96,x+100);put(68,1000u);put(100,1100u);}
 Bytes prefix(32);std::uint64_t tag=0x1000000000008001ull,reg=0xe;std::memcpy(prefix.data(),&tag,8);std::memcpy(prefix.data()+8,&reg,8);prefix.insert(prefix.end(),f.bytes.begin(),f.bytes.end());f.bytes=std::move(prefix);return f;
}
int main(){Pair p;auto a=make(1000,1,100,1),b=make(1032,2,200,2);Bytes out{1,2,3};
 assert(!p.push(a)&&p.push(b));assert(p.sample(150,out));unsigned x;std::memcpy(&x,out.data()+32+64,4);assert(x==1016);
 a.bytes.clear();b.bytes.clear();assert(p.sample(150,out));const auto before=out;
 fail=true;assert(!p.sample(150,out));fail=false;assert(out==before);
 assert(!p.sample(99,out)&&!p.sample(201,out)&&out==before);
 assert(!p.push(make(1048,4,300,3)));assert(!p.sample(250,out)); // gap baseline
 assert(p.push(make(1064,5,400,4))&&p.sample(350,out)); // new consecutive pair
 auto invalid=make(1080,6,500,5);invalid.identity.resource_generation=0;assert(!p.push(std::move(invalid))&&!p.sample(350,out));
 p.reset();assert(!p.sample(350,out));
 auto bad=make(1000,1,100,1);bad.bytes.resize(31);assert(!p.push(std::move(bad)));
 bad=make(1000,1,100,1);bad.bytes[0]=255;assert(!p.push(std::move(bad)));
 bad=make(1000,1,100,1);bad.bytes.resize((1u<<20)+16);assert(!p.push(std::move(bad)));
 auto first=make(1000,1,100,1),second=make(1032,2,200,2);
 assert(!p.push(first));second.bytes[16]^=1;assert(!p.push(second)&&!p.sample(150,out));
 // Allocation failure must retire partial history and preserve caller output.
 p.reset();assert(!p.push(first));auto next=make(1032,2,200,2);fail=true;assert(!p.push(std::move(next)));fail=false;assert(!p.sample(150,out));
 assert(!p.push(first));assert(p.push(make(1032,2,200,2)));const auto kept=out;fail=true;assert(!p.sample(150,out));fail=false;assert(out==kept);
 assert(p.sample(150,out));p.reset();assert(!p.sample(150,out));
}
'''
    cpp=tmp_path/'test.cpp';cpp.write_text(source);exe=tmp_path/'test'
    subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests/rendering/effects'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
