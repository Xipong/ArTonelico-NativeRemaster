#include "field_terrain.hpp"

// At maximum call depth, c.pc stops on the sweep itself. The only
// permitted transfer across this boundary is the caller's idle branch.
void step_boundary(Cpu&, unsigned pc, unsigned) {
    check(pc == 0x1c16b0, "unexpected field transfer");
}

#include "fixture.hpp"

namespace terrain {
constexpr unsigned Actor = 0x1700000, Near = Actor + 0x1000, Far = Near + 16;

void set_float(std::uint32_t address, float value) { st32(address,std::bit_cast<std::uint32_t>(value)); }

Cpu support_cpu() {
    auto c = cpu(1000000);
    c.r[5].w[0] = Actor;
    c.r[6].w[0] = Near;
    c.r[7].w[0] = Far;
    c.vu0.vf[0].w[3] = 0x3f800000u;
    return c;
}

std::array<std::uint32_t, 8> capture() {
    std::array<std::uint32_t, 8> result{};
    for (unsigned i = 0; i < result.size(); ++i) result[i] = ld32(Near + i * 4);
    return result;
}

void support() {
    st32(Map, 1 | (Width << 16) | (Width << 24));
    st32(Map+12, Cells);
    set_cell(0,0,{{8,3,3},{4,5,5},{0,10,10}});
    set_cell(1,0,{{12,0,0},{0x80 | 17,3,7},{0,10,10}});
    set_cell(0,1,{{21,1,1},{18,0,7},{0,10,10}});
    set_cell(1,1,{{0x60 | 19,7,3},{12,6,6}});
    set_cell(2,2,{{20,4,0},{0,8,8}});
    set_cell(2,3,{{3,1,1},{0x40 | 4,0,0}});
    at1_field_collision_source::publish(Map);

    for (const float x : {-0.20f,0.12f,0.49f,0.50f,0.51f,0.88f,1.05f,1.30f,1.70f,2.40f,3.80f,4.40f}) {
        for (const float z : {-0.17f,0.11f,0.48f,0.50f,0.52f,0.89f,1.01f,1.24f,1.73f,2.56f,3.90f,4.30f}) {
            for (const float radius : {0.0f,0.1f,7.0f,16.0f,29.0f}) {
                for (const unsigned tier : {0u,3u,7u,11u}) {
                    set_float(Actor + 24, radius);
                    set_float(Actor + 96, x * kCellSize);
                    set_float(Actor + 100, source_height_step(float(tier)));
                    set_float(Actor + 104, z * kCellSize);
                    const auto seed = [] {
                        for (unsigned i = 0; i < 4; ++i) {
                            set_float(Near + i * 4, i < 2 ? 1.0f : source_height_step(float(i * 3)));
                            set_float(Far + i * 4, i < 2 ? -256.0f * kHeightUnit : source_height_step(float(i * 3)));
                        }
                    };
                    seed();
                    auto stock = support_cpu();
                    original::support(stock, 0x1a6668);
                    const auto expected = capture();
                    seed();
                    auto native = support_cpu();
                    at1_field_collision_source::support(native);
                    check(stock.pc == Return && native.pc == Return, "support query return");
                    if (expected != capture()) {
                        std::cerr << "native support differs at cell coordinates " << x << ", " << z
                                  << " radius " << radius << " height tier " << tier << '\n';
                        throw std::runtime_error("support envelopes changed");
                    }
                }
            }
        }
    }
    std::cout << "PASS collision support across authored layers, ramps, cell edges and dynamic seeds\n";
}
}

namespace projection {
using Vec=std::array<double,4>;
using Matrix=std::array<Vec,4>; // column vectors
struct Floor {double y,xs,zs;}; // y = y + xs*x + zs*z
struct XY {double x,y;};
struct Hit {double x,y,z,w;};
std::uint32_t bits(float f){return std::bit_cast<std::uint32_t>(f);}
XY original(const Matrix&m,const Vec&p,bool wide){
    constexpr unsigned In=0x1600000, Out=0x1600010, Ret=0x140180;
    Cpu c{};c.r[4].w[0]=Out;c.r[5].w[0]=In;c.r[6].w[0]=1;c.r[31].w[0]=Ret;
    c.vu0.vf[0].w[3]=bits(1.0f);c.budget=10000;
    for(unsigned k=0;k<4;++k){
        st32(In+4*k,bits(p[k]));
        for(unsigned i=0;i<4;++i)c.vu0.vf[20+k].w[i]=bits(m[k][i]);
    }
    original::project(c);check(c.pc==Ret,"original return");
    // Source raster uses the quantized edge packed into GIF, not original
    // 4:3 visibility flag (we also check points outside it for Hor+ inversion).
    const double x=double(ld32(Out))/16-1728;
    const double y=double(ld32(Out+4))/16-1824;
    return {wide?0.75*x+80:x,y};
}
std::optional<Hit> hit(const Matrix&m,XY p,bool wide,Floor f){
    if(!(p.x>=0&&p.x<640&&p.y>=0&&p.y<448))return {};
    const Vec pixel{(wide?(p.x-80)/.75:p.x)+1728,p.y+1824,0,0};
    double xc[2],zc[2],rhs[2];
    for(unsigned row=0;row<2;++row){
        const auto c=[&](unsigned j){return m[j][row]-pixel[row]*m[j][3];};
        xc[row]=c(0)+c(1)*f.xs;zc[row]=c(2)+c(1)*f.zs;rhs[row]=-c(3)-c(1)*f.y;
    }
    const double det=xc[0]*zc[1]-zc[0]*xc[1];
    if(!std::isfinite(det)||std::abs(det)<1e-8)return {};
    const double x=(rhs[0]*zc[1]-zc[0]*rhs[1])/det,z=(xc[0]*rhs[1]-rhs[0]*xc[1])/det;
    const auto y=f.y+f.xs*x+f.zs*z;
    const auto w=m[0][3]*x+m[1][3]*y+m[2][3]*z+m[3][3];
    if(!(w>0)||!std::isfinite(w))return {};
    return Hit{x,y,z,w};
}
void run(){
    const Matrix m={Vec{512,0,0,0},Vec{0,512,0,0},Vec{2048,1948,1,1},Vec{204800,219800,100,100}};
    unsigned n=0;
    for(auto wide:{false,true})for(auto floor:{Floor{0,0,0},Floor{-12,0,0},Floor{-12,.15,-.07}}){
        for(double x:{-80.,-30.,0.,40.,75.})for(double z:{-10.,15.,25.,45.,74.}){
            const double y=floor.y+floor.xs*x+floor.zs*z;
            const XY xy=original(m,{x,y,z,1},wide);
            if(xy.x<0||xy.x>=640||xy.y<0||xy.y>=448)continue;
            const auto h=hit(m,xy,wide,floor);
            check(h&&std::abs(h->x-x)<.4&&std::abs(h->z-z)<.4,"source quantized roundtrip");
            ++n;
        }
    }
    // A visible original floor point can be occluded by another encoded
    // layer along the same ray. Closest positive W ranks these witnesses;
    // a non-floor occluder would separately require depth/geometry evidence.
    const auto xy=original(m,{0,0,60,1},true);
    const auto ground=hit(m,xy,true,{0,0,0});
    const auto foreground=hit(m,xy,true,{-8,0,0});
    check(ground&&foreground&&foreground->w<ground->w,"raised layer obscures rear floor");
    check(!hit(m,{-1,224},true,{0,0,0}),"outside viewport");
    check(!hit(Matrix{},xy,true,{0,0,0}),"degenerate projection");
    const auto behind=original(m,{0,0,-400,1},true);
    check(behind.x>=0&&behind.x<640&&behind.y>=0&&behind.y<448,"behind witness in aperture");
    check(!hit(m,behind,true,{0,0,0}),"behind camera");
    std::cout<<"PASS: "<<n<<" quantized-source roundtrips, layered floor order, offscreen/degenerate/behind rejection. Controlled camera; not live depth."<<std::endl;
}
}

void motion(){
    constexpr unsigned Actor=0xd0ad50,Map=0xd088a0,Stack=0x1b00000,Pos=Actor+96;
    Cpu c{};
    c.r[17].w[0]=Actor;c.r[19].w[0]=Map;c.r[29].w[0]=Stack;c.budget=10000;
    st32(Pos,std::bit_cast<std::uint32_t>(26.0f));st32(Pos+8,std::bit_cast<std::uint32_t>(24.0f));
    st32(Stack,std::bit_cast<std::uint32_t>(26.0f));st32(Stack+8,std::bit_cast<std::uint32_t>(30.0f));
    st16(Actor+1580,64);
    const Cpu quiet=c;
    original::step(c, 0, kMaxDepth);
    check(c.pc==0x1c16b0&&ld16(Actor+1580)==64,"stock quiet branch not touched");
    c=quiet;c.r[2].d[0]=1; // actual native semantic result emitted by Walk::drive
    original::step(c, 0, kMaxDepth);
    check(c.pc==0x1a3b4c&&c.r[31].w[0]==0x1c15a4,"actual native sweep call/return");
    check(c.r[4].w[0]==Map&&c.r[5].w[0]==Actor&&c.r[6].w[0]==Pos&&
        c.r[7].w[0]==Stack&&c.r[8].w[0]==Stack+40,"actual collision argument ABI");
    check(ld16(Actor+1580)==54&&c.budget==10000-23,"stock timer/budget accumulation");
    check(ld32(Pos+8)==std::bit_cast<std::uint32_t>(24.0f)&&ld32(Stack+8)==std::bit_cast<std::uint32_t>(30.0f),
        "only original sweep can commit candidate to live position");
    std::cout<<"PASS original field motion branch and collision ABI; stop before physics\n";
}

int main(int argc, char** argv) {
    check(argc == 3, "expected oracle and retail ELF");
    const std::string_view probe = argv[1];
    if (probe == "projection") projection::run();
    else if (probe == "motion") motion();
    else if (probe == "support") {
        ee_fixture::load_retail_payload(argv[2], g_ram, 9974324);
        terrain::support();
    } else throw std::runtime_error("unknown field oracle");
}
