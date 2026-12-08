#include "at1_field_floor_picker.hpp"

#include <bit>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
using namespace at1::field_grid;
using World = std::array<float,3>;
using Matrix = std::array<float,16>;
constexpr unsigned map = 64, cells = 128, records = 1024, width = 10, depth = 10;
constexpr World start{26,0,24};
constexpr Matrix perspective{512,0,0,0, 0,512,0,0,
    2048,1948,1,1, 204800,219800,100,100};

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
struct Fixture {
    std::vector<std::uint8_t> ram = std::vector<std::uint8_t>(4096);
    Fixture() { ram[map+2]=width; ram[map+3]=depth; put(map+12,cells); }
    void put(unsigned a, unsigned v) {
        for (unsigned i=0;i<4;++i) ram[a+i]=std::uint8_t(v>>(i*8));
    }
    unsigned cell(unsigned x, unsigned z) const { return cells+8*(z*width+x); }
    void set(unsigned x, unsigned z, std::initializer_list<Record> list) {
        const auto c=cell(x,z);
        unsigned r=records+24*(z*width+x);
        ram[c]=std::uint8_t(list.size());
        put(c+4,r);
        for (Record v : list) {
            ram[r++]=v.tag; ram[r++]=v.height0; ram[r++]=v.height1;
        }
    }
    std::optional<World> project(const Matrix& matrix, int x, int y, float scale, World from) const {
        const auto source = collision_source::identify(ram, map);
        if (!source.cells) return {};
        return pick(CollisionField::import(ram, map, source), matrix, x, y, scale, from);
    }
    std::optional<World> click(World target, Matrix m=perspective, World from=start,
                               float x_scale=at1::camera::classic_x_scale) const {
        const auto v=[&](unsigned i) {
            return m[i]+0.0; // Retain double in the source projection fixture.
        };
        const auto project=[&](unsigned r) {
            return v(r)*target[0]+v(r+4)*target[1]+v(r+8)*target[2]+v(r+12);
        };
        const auto w=project(3);
        const auto x=at1::camera::project_x(project(0)/w-1728,640,x_scale);
        const auto y=project(1)/w-1824;
        return this->project(m,int(x*65536/640),int(y*65536/448),x_scale,from);
    }
};
}

int main() {
    Fixture f;
    const World target{28,0,42};
    check(!f.click(target),"empty map");
    f.set(0,0,{{0,0,0}});
    const auto kept=f.ram;
    const auto result=f.click(target);
    check(result && std::hypot((*result)[0]-target[0],(*result)[2]-target[2])<0.2,"flat floor roundtrip");
    check(f.ram==kept,"RAM read-only");
    f.set(2,0,{{31,0,0}});
    check(f.click(target).has_value(),"an off-ray unknown shape cannot hide the clicked floor");
    f.set(2,0,{});
    // Orthographic isometric rooms have a constant, positive clip W.
    const Matrix isometric{905,226,876,0, 0,1239,-320,0, 905,-226,-876,0,
                           2048*1024,2048*1024,0,1024};
    const auto iso_hit=f.click(target,isometric);
    check(iso_hit && std::hypot((*iso_hit)[0]-target[0],(*iso_hit)[2]-target[2])<0.1,
          "constant-W field camera selects the displayed floor");
    auto sideways=perspective;
    for(unsigned i=0;i<4;++i)std::swap(sideways[i],sideways[8+i]);
    sideways[12]-=24*512;
    check(f.click({42,0,24},sideways).has_value(),"horizontal ray along one grid row");
    {
        // A live level may be replaced at exactly the same guest addresses.
        // Published pointers and gameplay queries share the same lifetime.
        CollisionOwner owner;
        const auto* field=owner.field(f.ram,map);
        const auto generation=owner.generation();
        auto* cell=field->cell(0,0);
        check(field->sample_height(*cell,{28,42},-30,true)==0,"published spawn surface");
        f.set(0,0,{{0,1,1},{0x40,2,2}});
        check(owner.field(f.ram,map)->sample_height(*cell,{28,42},-30,false)==0,
              "queries see the published field until its lifetime ends");
        owner.retire();
        check(!owner.field(f.ram,map),"field unavailable while source replaces the room");
        owner.reset();
        field=owner.field(f.ram,map);
        cell=field->cell(0,0);
        check(owner.generation()!=generation,"same-address room has a distinct generation");
        check(field->sample_height(*cell,{28,42},-30,true)==source_height_step(1),"category excluded for spawn");
        check(field->sample_height(*cell,{28,42},-30,false)==source_height_step(2),"point query includes every layer");
        check(field->obstructed(*cell,5,6),"authored unconditional obstacle category");
    }
    f.set(0,0,{{6,0,0}});
    check(!f.click(target),"point outside partial footprint");
    f.set(0,0,{{0x20,0,0}});
    check(!f.click(target),"category 1 rejected");
    f.set(0,0,{{0,0,0},{0,0,1}});
    check(!f.click(target),"distinct projected layers");
    f.set(0,0,{{0,0,0},{0x20,0,1}});
    check(!f.click(target),"unsupported foreground does not pick through");
    f.set(0,0,{{0,0,2}});
    check(!f.click({28,-2*kHeightUnit,42}),"out of current height tier");
    f.set(0,0,{{20,0,1}});
    const World on_ramp{30,-30*kHeightUnit/kCellSize,33};
    const auto ramp=f.click(on_ramp);
    check(ramp && std::abs((*ramp)[1]-on_ramp[1])<0.1,"ramp hit");
    f.set(0,0,{{0,0,0}});
    check(!f.project(perspective,-1,32768,1.f,start),"offscreen left");
    check(!f.project(perspective,32768,65536,1.f,start),"offscreen bottom");
    check(!f.project({},32768,32768,1.f,start),"degenerate camera");
    check(!f.project(perspective,32768,32768,0.f,start),"invalid display chart");
    auto behind=perspective;
    for (auto& v:behind) v=-v;
    check(!f.click(target,behind),"behind camera");
    auto nonfinite=perspective;
    nonfinite[5]=std::numeric_limits<float>::infinity();
    check(!f.project(nonfinite,32768,32768,1.f,start),"nonfinite camera");
    f.set(0,0,{{31,0,0}});
    check(!f.click(target),"unknown shape");
    f.put(f.cell(0,0)+4,0xfffffff8u);
    check(!f.click(target),"record span out of RAM");
    f.put(f.cell(0,0)+4,cells);
    check(!f.click(target),"record aliases cell table");
    f.ram[f.cell(0,0)]=0;
    f.set(1,4,{{0,0,0}});
    f.set(4,0,{{31,0,0}}); // An unknown shape in a neighboring row is outside this ray.
    const World far{90,0,325};
    const auto distant=f.click(far);
    check(distant && std::hypot((*distant)[0]-far[0],(*distant)[2]-far[2])<0.2,
          "visible floor beyond four cells is selectable across the room");
    // At the centre of this downward view both projection equations
    // constrain X/Z only. Its grid projection is a point, not a line.
    const Matrix overhead{512,0,0,0,2048,2048,1,1,0,512,0,0,
                          204800-512*far[0],204800-512*far[2],100,100};
    const auto below=f.project(overhead,32768,32768,1,start);
    check(below && *below==far,"straight down ray selects only its own cell");
    check(!f.project(perspective,32768,32768,1.f,{-1,0,0}),"source actor outside map");
    f.put(map+12,0xfffffff8u);
    check(!f.click(target),"cell span out of RAM");
    Fixture wide;
    for (unsigned x=0;x<3;++x) wide.set(x,0,{{0,0,0}});
    auto shifted=perspective;
    shifted[12]-=105*512;
    const World center{105,0,20}, left{10,0,20}, right{200,0,20};
    constexpr auto scale=at1::camera::wide_x_scale;
    check(!wide.click(left,shifted,center) && !wide.click(right,shifted,center),"side floor is offscreen in 4:3");
    for (const auto point : {left,right}) {
        const auto wide_hit=wide.click(point,shifted,center,scale);
        check(wide_hit && std::hypot((*wide_hit)[0]-point[0],(*wide_hit)[2]-point[2])<0.03,
              "native 16:9 side floor roundtrip");
    }
    const auto viewport_y=int((124+25000./120)*65536/448);
    const auto edge=[&](int x) {return wide.project(shifted,x,viewport_y,scale,center);};
    check(edge(0) && edge(65535),"first and last points inside the wide viewport");
    check(!edge(-1) && !edge(65536),"wide viewport is half-open even when floor continues");
    wide.set(2,0,{});
    check(!wide.click(right,shifted,center,scale),"wide viewport does not invent an absent floor");
    wide.set(2,0,{{0x20,0,0}});
    check(!wide.click(right,shifted,center,scale),"wide viewport does not accept a blocked collision category");
    std::cout<<"PASS field floor picker bounded projection and refusal fixtures\n";
}
