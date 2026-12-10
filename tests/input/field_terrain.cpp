#include "field_terrain.hpp"

void unexpected(Cpu&, unsigned pc, unsigned) {
    throw std::runtime_error("unexpected terrain target " + std::to_string(pc));
}

#include "fixture.hpp"

namespace footprint {
using namespace original;

constexpr std::uint32_t Stack=0x1e00000, Rec=0x1600000, Verts=Rec+16, Count=Rec+80, P=Rec+96, Ret=0x140180;
std::uint32_t bits(float f){return std::bit_cast<std::uint32_t>(f);}
float readf(std::uint32_t a){return std::bit_cast<float>(ld32(a));}
Cpu cpu(){Cpu c{};c.r[29].w[0]=Stack;c.r[31].w[0]=Ret;return c;}
bool close(double a,double b){return std::abs(a-b)<0.005;}
void run() {
    const double cell=readf(0xa788d4), height_unit=readf(0xa788dc);
    unsigned count=0;
    for(unsigned mode=0;mode<8;++mode)for(unsigned kind=0;kind<21;++kind){
        st8(Rec,kind|(mode<<5));
        std::fill_n(g_ram+Verts,64,0xcc);
        auto c=cpu();
        c.r[4].w[0]=Rec;c.r[5].w[0]=Verts;c.r[6].w[0]=Count;
        shape(c);
        check(c.pc==Ret && c.r[29].w[0]==Stack,"shape ABI");
        const auto points=ld32(Count);
        const auto footprint=at1::field_grid::decode_footprint({std::uint8_t(kind|(mode<<5)),0,0});
        check(footprint.count==points,"native footprint count mismatch");
        check(points==3||points==4,"convex shape vertex count");
        for(unsigned i=0;i<points;++i){
            const auto x=readf(Verts+16*i),y=readf(Verts+16*i+4),z=readf(Verts+16*i+8);
            check(bits(x)==bits(footprint.vertices[i].x)&&bits(z)==bits(footprint.vertices[i].z),"native footprint vertex mismatch");
            check(x>=0 && x<=cell && z>=0 && z<=cell && y==0,"unexpected retail local footprint");
            if(mode==0)std::cout<<"shape "<<kind<<" vertex "<<i<<" "<<x/cell<<" "<<z/cell<<"\n";
        }
        for(unsigned i=0;i<5;++i)for(unsigned j=0;j<5;++j)for(const unsigned lo:{0u,3u,12u,255u})
        for(const unsigned hi:{0u,3u,12u,255u}){
            const double x=double(i)/4,z=double(j)/4;
            st8(Rec+1,lo);st8(Rec+2,hi);
            st32(P,bits(float((4+x)*cell)));st32(P+8,bits(float((5+z)*cell)));
            c=cpu();c.r[4].w[0]=4;c.r[4].w[1]=5;c.r[5].w[0]=Rec;c.r[6].w[0]=P;
            height(c);
            check(c.pc==Ret && c.r[29].w[0]==Stack,"height ABI");
            double t=1;
            if(kind==17)t=1-x;
            if(kind==18)t=z;
            if(kind==19)t=1-z;
            if(kind==20)t=x;
            const double expect=-height_unit*(lo*(1-t)+hi*t);
            using namespace at1::field_grid;
            const auto decoded=decode_surface({std::uint8_t(kind|(mode<<5)),std::uint8_t(lo),std::uint8_t(hi)});
            const auto observed=decoded.height({source_cell_axis(4),source_cell_axis(5)}, {readf(P),readf(P+8)});
            check(observed==std::bit_cast<float>(c.f[0]),"native height contrast mismatch");
            if(!close(std::bit_cast<float>(c.f[0]),expect))std::cerr<<"height mismatch "<<kind<<" "<<mode<<" "<<i<<" "<<j<<" "<<lo<<" "<<hi<<" actual="<<std::bit_cast<float>(c.f[0])<<" expected="<<expect<<"\n";
            check(close(std::bit_cast<float>(c.f[0]),expect),"retail encoded height mismatch");
            ++count;
        }
    }
    std::cout<<"PASS: "<<count<<" original floor height queries, 168 original footprint decodes. Synthetic descriptors; no live map."<<std::endl;
}
}

namespace terrain {
void queries() {
    st32(Map, 1 | (Width << 16) | (Width << 24));
    st32(Map+12, Cells);
    set_cell(0,0,{{0,0,0},{0x20,1,1},{0x40,10,10},{1,5,5}});
    set_cell(1,0,{{0x80 | 17,3,7},{0,10,10}});
    set_cell(0,1,{{18,0,7},{0,10,10}});
    set_cell(1,1,{{0x60 | 19,7,3},{12,6,6}});
    set_cell(2,2,{{20,4,0},{31,0,5}});
    at1_field_collision_source::publish(Map);

    for (const float x : {-2.0f,-0.5f,0.0f,0.5f,1.0f,1.25f,1.75f,2.25f,2.75f,3.0f,4.0f}) {
        for (const float z : {-1.0f,-0.25f,0.0f,0.25f,0.75f,1.0f,1.25f,2.25f,2.75f,3.0f,4.0f}) {
            for (const float y : {-2.0f,0.0f,1.0f,2.5f,4.0f,6.0f,8.0f,10.0f,255.0f}) {
                for (unsigned kind = 0; kind < 2; ++kind) {
                    auto stock = cpu();
                    stock.f[12] = std::bit_cast<std::uint32_t>(x);
                    stock.f[13] = std::bit_cast<std::uint32_t>(z);
                    stock.f[14] = std::bit_cast<std::uint32_t>(y);
                    auto native = stock;
                    original::query(stock, kind == 0 ? 0x19f818 : 0x19f980);
                    at1_field_collision_source::point_height(native, kind == 0);
                    check(stock.pc == Return && native.pc == Return, "point height return");
                    check(stock.f[0] == native.f[0], "native point height changed retail output");
                }
            }
        }
    }

    for (int x = -1; x <= 4; ++x) for (int z = -1; z <= 4; ++z) {
        for (int lower = -1; lower <= 12; ++lower) for (int upper = lower; upper <= 13; ++upper) {
            auto stock = cpu();
            stock.r[5].sd[0] = x;
            stock.r[6].sd[0] = z;
            stock.r[7].sd[0] = lower;
            stock.r[8].sd[0] = upper;
            auto native = stock;
            original::query(stock, 0x19fac4);
            at1_field_collision_source::obstacle(native);
            check(stock.pc == Return && native.pc == Return && stock.r[2].d[0] == native.r[2].d[0],
                  "native obstacle result changed retail output");
        }
    }
    std::cout << "PASS authored-cell queries match retail point height and obstacle results\n";
}
}

int main(int argc, char** argv) {
    check(argc == 3, "expected oracle and retail ELF");
    ee_fixture::load_retail_payload(argv[2], g_ram, 9974324);
    const std::string_view probe = argv[1];
    if (probe == "decoder") footprint::run();
    else if (probe == "queries") terrain::queries();
    else throw std::runtime_error("unknown terrain oracle");
}
