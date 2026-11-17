#include "native_input_coordinates.hpp"
#include "ps2/native_video.hpp"
#include <array>
#include <cassert>
#include <climits>
#include <cstdint>
#include <iostream>

// Frozen original State::viewport arithmetic; aspect selection remains external.
bool original(ps2::native_video::Rect r,int x,int y,int &nx,int &ny) {
    if (!r.width || !r.height || x < r.x || y < r.y || x >= r.x + r.width || y >= r.y + r.height) return false;
    nx = static_cast<int>(static_cast<std::int64_t>(x - r.x) * 65536 / r.width);
    ny = static_cast<int>(static_cast<std::int64_t>(y - r.y) * 65536 / r.height);
    return true;
}
std::uint64_t checks=0;
void compare(int w,int h,bool wide,int x,int y) {
    const auto r=ps2::native_video::fit(w,h,wide);
    int ox=77,oy=99,nx=77,ny=99;
    const bool a=original(r,x,y,ox,oy);
    const bool b=desktop_input::normalize_pointer({r.x,r.y,r.width,r.height},x,y,nx,ny);
    assert(a==b&&ox==nx&&oy==ny);
    if(b)assert(nx>=0&&nx<65536&&ny>=0&&ny<65536);
    ++checks;
}
int main() {
    constexpr std::array<int,13> dimensions{INT_MIN,-1,0,1,2,3,9,640,720,1920,2560,32767,INT_MAX};
    for(auto w:dimensions)for(auto h:dimensions)for(bool wide:{false,true}) {
        const auto r=ps2::native_video::fit(w,h,wide);
        for(auto x:std::array<int,7>{INT_MIN,-1,0,r.x,r.x+r.width-1,r.x+r.width,INT_MAX})
        for(auto y:std::array<int,7>{INT_MIN,-1,0,r.y,r.y+r.height-1,r.y+r.height,INT_MAX})compare(w,h,wide,x,y);
    }
    std::uint64_t state=0x932cbae01234ull;
    auto next=[&](){state^=state<<13;state^=state>>7;state^=state<<17;return state;};
    for(unsigned i=0;i<100000;++i) {
        const int w=int(next()&INT_MAX),h=int(next()&INT_MAX);const bool wide=next()&1;
        compare(w,h,wide,int(next()&INT_MAX),int(next()&INT_MAX));
        const auto r=ps2::native_video::fit(w,h,wide);
        compare(w,h,wide,r.x+r.width/2,r.y+r.height/2);
    }
    int x=41,y=43;
    assert(!desktop_input::normalize_pointer({0,0,-1,5},0,0,x,y)&&x==41&&y==43);
    assert(!desktop_input::normalize_pointer({INT_MIN,INT_MIN,INT_MAX,INT_MAX},INT_MAX,INT_MAX,x,y)&&x==41&&y==43);
    assert(desktop_input::normalize_pointer({INT_MIN,INT_MIN,INT_MAX,INT_MAX},-2,-2,x,y)&&x==65535&&y==65535);
    std::cout<<"coordinate parity PASS "<<checks<<"\n";
}
