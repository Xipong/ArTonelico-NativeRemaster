#include "gs/gpu/rt_nearest_compat.hpp"
#include <cassert>
#include <iostream>
#include <random>
using namespace ps2::gs::compat::rt_nearest;
int main() {
    std::mt19937 rng(17);
    unsigned accepted=0, rejected=0;
    for(unsigned t=0;t<100000;++t) {
        int a=int(rng()%65536)-32768,b=int(rng()%65536)-32768;
        unsigned u=rng()%16384,v=rng()%16384,s=2+rng()%5;
        int lo=rng()%2000,hi=lo+rng()%(2048-lo);
        Axis out{99,98,97,96};
        if(!axis(a,b,u,v,lo,hi,s,out)) {
            ++rejected;
            assert(out.base==99 && out.pixel==98 && out.sample==97 && out.denominator==96);
            continue;
        }
        ++accepted;
        assert(out.denominator>0);
        for(int x:{lo,hi}) for(unsigned k=0;k<s;++k) {
            std::int64_t D=32ll*(b-a),N=2ll*s*(b-a)*u+(std::int64_t(v)-u)*(32ll*s*x+32ll*k+16ll*(1-int(s))-2ll*s*a);
            if(D<0){N=-N;D=-D;}
            auto expected=N/D-(N%D<0);
            auto n=out.base+out.pixel*(x-lo)+out.sample*int(k);
            auto got=n/out.denominator-(n%out.denominator<0);
            assert(got==expected);
        }
    }
    for(unsigned s=2;s<=6;++s) {
        Axis out;
        assert(axis(0,256,8,136,0,15,s,out));
        assert(source_inside(out,15,s,64,0,8));
        assert(!source_inside(out,15,s,64,0,7));
        assert(!source_inside(out,15,s,0,0,8));
        assert(!source_inside(out,15,s,2049,0,8));
        assert(!source_inside(out,15,s,64,-1,8));
        assert(!source_inside(out,15,s,64,8,7));
    }
    Axis a{1,2,3,4};
    assert(!axis(0,0,0,1,0,1,2,a));
    assert(!axis(-65536,16,0,1,0,1,2,a));
    assert(!axis(0,65536,0,1,0,1,2,a));
    assert(!axis(0,16,16384,1,0,1,2,a));
    assert(!axis(0,16,0,16384,0,1,2,a));
    assert(!axis(0,16,0,1,-1,1,2,a));
    assert(!axis(0,16,0,1,2,1,2,a));
    assert(!axis(0,16,0,1,0,2048,2,a));
    assert(!axis(0,16,0,1,0,1,1,a));
    assert(!axis(0,16,0,1,0,1,7,a));
    assert(a.base==1 && a.pixel==2 && a.sample==3 && a.denominator==4);
    assert(accepted && rejected);
    std::cout<<accepted<<" admitted "<<rejected<<" refused; boundary checks passed\n";
}
