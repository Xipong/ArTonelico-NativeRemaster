#include "at1_room_visibility.hpp"
#include <ctime>
#include <cstdlib>
#include <iostream>
#include <string_view>
using namespace ps2::scene_source;
constexpr Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
int main(int argc,char **argv) {
    const std::string_view scenario=argc>1 ? argv[1] : "held";
    constexpr unsigned queries=16384,members=4096;
    auto geometry=std::make_shared<WorldGeometry>();geometry->count=1;
    std::vector<RoomPlacement> placements;
    for(unsigned i=0;i<members;++i)
        placements.push_back({{0,0,geometry},{float(i%64)*32,float(i/64)*32,0,1}});
    RoomVisibility room(std::move(placements));
    Camera camera;camera.identity=1;camera.generation=1;camera.view=identity;camera.projection=identity;
    camera.projection[0][0]=camera.projection[1][1]=camera.projection[3][3]=1024;
    const Basis basis{identity[0],identity[1],identity[2]};
    const auto observe=[&](unsigned i) {
        camera.sample=i+1;camera.time={1,i};
        camera.view[3][0]=scenario=="held" ? -256.f : scenario=="two-apertures" ? -256.f*float(i%2+1) : -float(i%4096)*.25f;
        const auto aperture=RoomAperture::make(camera,basis,{640,448,1.f},{0,0});
        if(!aperture)throw std::runtime_error("benchmark camera was not admitted");
#ifdef RETAINED
        const auto sample=room.sample(*aperture);const auto &mask=*sample;
#else
        const auto mask=room.visible_mask(*aperture);
#endif
        return unsigned(mask[i%members])+unsigned(mask[(i*31)%members]);
    };
    observe(0); // index construction is identical and outside the steady/cold-camera comparison
    unsigned sum=0;const auto start=std::clock();
    for(unsigned i=0;i<queries;++i)sum+=observe(i);
    const auto duration=1000.*double(std::clock()-start)/CLOCKS_PER_SEC;
    std::cout << scenario << ',' << queries << ',' << members << ',' << duration << ',' << sum;
#ifdef RETAINED
    const auto work=room.sample_work();
    std::cout << ',' << work.requests << ',' << work.reused << ',' << work.materialized;
#endif
    std::cout << '\n';
}
