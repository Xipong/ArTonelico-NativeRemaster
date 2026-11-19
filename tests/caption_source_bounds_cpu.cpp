// Production caption endpoint gate only; no retail/catalog/renderer acceptance.
#include "../native/at1_texture_labels.cpp"
#include <iostream>
#include <source_location>

namespace {
unsigned checks=0;
void check(bool value,std::source_location at=std::source_location::current()) {
    ++checks;
    if(!value)throw std::runtime_error("source caption bounds at line "+std::to_string(at.line()));
}
std::uint64_t xyz(unsigned x,unsigned y) {
    return std::uint64_t(x)|(std::uint64_t(y)<<16)|(0x12345678ull<<32);
}
}
int main() try {
    using ps2::at1_texture_labels::source_packet_bounds;
    for(int x:{(1728+519)*16,(1728+523)*16,(1728+530)*16})
    for(int width:{26,28,64})for(int height:{14,18}) {
        const int y=(1824+350)*16;
        at1::native_ui::TextureTail tail{};
        tail.xyz0=xyz(x,y);tail.xyz1=xyz(x+width*16,y+height*16);
        check(source_packet_bounds(tail,x,y,width,height));
        auto transformed=tail;
        transformed.xyz0=ps2::at1_battle_hud::right_xyz(tail.xyz0);
        transformed.xyz1=ps2::at1_battle_hud::right_xyz(tail.xyz1);
        check(transformed.xyz0!=tail.xyz0 || transformed.xyz1!=tail.xyz1);
        check(!source_packet_bounds(transformed,x,y,width,height));
        // One changed fixed16 lane is already another source packet, even
        // if its rounded pixel footprint would look the same on screen.
        for(unsigned lane:{0u,16u}) {
            auto first=tail;first.xyz0^=1ull<<lane;
            auto second=tail;second.xyz1^=1ull<<lane;
            check(!source_packet_bounds(first,x,y,width,height));
            check(!source_packet_bounds(second,x,y,width,height));
        }
        check(!source_packet_bounds(tail,x,y,0,height));
        check(!source_packet_bounds(tail,x,y,width,-1));
        check(!source_packet_bounds(tail,x,y,width+1,height));
        check(!source_packet_bounds(tail,-1,y,width,height));
        check(!source_packet_bounds(tail,65536,y,width,height));
    }
    std::cout<<"PASS raw caption endpoint gate rejects legacy wide packets; "<<checks<<" checks; NO RETAIL OR GPU\n";
} catch(const std::exception &e) { std::cerr<<e.what()<<'\n';return 1; }
