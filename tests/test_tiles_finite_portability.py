"""Compile the production SIMD finite predicate with GCC, no renderer build."""
from pathlib import Path
import os
import subprocess
ROOT=Path(__file__).resolve().parents[1]
def test_tiles_finite_predicate(tmp_path):
    source=(ROOT/'upstream/runtime/runtime/src/gs/gpu/tiles.cpp').read_text()
    begin=source.index('    const V4 limit =')
    end=source.index('    if (!(finite[0]',begin)
    predicate=source[begin:end]
    assert '__builtin_elementwise_abs' not in predicate
    cpp=tmp_path/'finite.cpp';exe=tmp_path/'finite'
    cpp.write_text(r'''
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
using V4=double __attribute__((vector_size(32)));
using M4=long long __attribute__((vector_size(32)));
void check(V4 ca,V4 cb,V4 cc){
'''+predicate+r'''
 for(unsigned i=0;i<4;++i)assert(bool(finite[i])==(std::isfinite(ca[i])&&std::isfinite(cb[i])&&std::isfinite(cc[i])));
}
int main(){
 const double max=std::numeric_limits<double>::max();
 const std::array<double,15> values{0.,-0.,1.,-1.,max,-max,std::numeric_limits<double>::min(),-std::numeric_limits<double>::min(),std::numeric_limits<double>::denorm_min(),-std::numeric_limits<double>::denorm_min(),INFINITY,-INFINITY,std::numeric_limits<double>::quiet_NaN(),-std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::signaling_NaN()};
 for(auto a:values)for(auto b:values)for(auto c:values)check(V4{a,b,c,a},V4{b,c,a,b},V4{c,a,b,c});
 std::uint64_t seed=0xbefedda123456789ull;
 auto next=[&]{seed^=seed<<13;seed^=seed>>7;seed^=seed<<17;return std::bit_cast<double>(seed);};
 for(unsigned i=0;i<10000;++i)check(V4{next(),next(),next(),next()},V4{next(),next(),next(),next()},V4{next(),next(),next(),next()});
}
''')
    subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O2','-mavx2','-fsanitize=undefined','-fno-sanitize-recover=all',str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
