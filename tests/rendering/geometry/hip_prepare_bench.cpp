// CPU boundary probe: reprepare and consume a camera-sorted HiP part.
// Build with -O2 -std=c++20 -mavx2 -ffp-contract=off and native/runtime/engine includes.
#include "at1_hip_scene.hpp"
#include "../../fixtures/ee_ram_only.hpp"
#include "../../fixtures/retail_ee_image.hpp"
#include <ctime>
#include <cstdio>
#include <string>

using namespace ps2;

int main(int argc,char **argv) try {
    if(argc!=5)throw std::runtime_error("arguments: retail ELF, grid side, samples, uniform|mixed");
    const unsigned side=std::stoul(argv[2]),samples=std::stoul(argv[3]);
    const std::string mode=argv[4];
    if(side<2 || side>256 || samples<2 || samples>10000 || (mode!="uniform" && mode!="mixed"))
        throw std::runtime_error("invalid HiP preparation benchmark input");
    const auto cpu_now=[] {
        timespec t{};
        if(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t))throw std::runtime_error("thread CPU clock");
        return t.tv_sec*1'000'000'000LL+t.tv_nsec;
    };
    ee_fixture::load_retail_payload(argv[1],g_ram);
    constexpr unsigned shape=0x1000000,part=shape+16,section=part+16,descriptor=section+48,state=0x1600000;
    auto &owned=hip_scene::ordered_shapes[shape];owned.object=shape;owned.lifetime=1;
    auto &piece=owned.parts.emplace_back();auto &chunk=piece.sections.emplace_back();
    chunk.address=section;chunk.descriptor=descriptor;chunk.flags=3;
    for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x) {
        scene_source::WorldVertex vertex{};
        vertex.local={float(x),float(y),float((x*313+y*1437)%101),.1f};
        vertex.normal={0,0,1,.2f};vertex.q=.15f;vertex.uv_w=.05f;
        if(mode=="mixed" && (x+y)%11==0)vertex.q=.25f;
        chunk.vertices.push_back(vertex);
    }
    for(unsigned y=0;y+1<side;++y)for(unsigned x=0;x+1<side;++x) {
        const auto first=y*side+x;
        chunk.triangles.push_back({first,first+1,first+side});
        chunk.triangles.push_back({first+1,first+side+1,first+side});
    }
    for(const auto &triangle:chunk.triangles)chunk.authored_order.insert(chunk.authored_order.end(),triangle.begin(),triangle.end());
    const auto admission_start=cpu_now();
    chunk.freeze_vertices(true);
    const auto admission_us=double(cpu_now()-admission_start)/1000.;
    st32(shape+12,1);st32(part+4,(descriptor+16+64*chunk.frozen->vertices->size()-part-16)/4);st32(part+12,1);
    st32(section+4,1);st32(state,shape);st32(state+16,250);st32(state+56,state+64);st32(state+64,part);
    const auto bits=[](float f){return std::bit_cast<unsigned>(f);};
    std::vector<double> prepare,consume,total;
    std::uint64_t checksum=0;std::size_t meshes=0;
    double cold_us=0;
    for(unsigned i=0;i<samples+8;++i) {
        owned.update({{0,0,0,bits(1.f)},{bits(float(side)),bits(float(side)),bits(float(4*side)),bits(1.f)},
                      {0,0,0,bits(1.f)}}, {bits(.25f),bits(.75f),bits(.25f),bits(float(i))});
        const auto begin=cpu_now();
        const auto next=hip_scene::prepare_part(state,0);
        const auto prepared=cpu_now();meshes=next->meshes.size();
        for(std::size_t m=0;m<meshes;++m) {
            const auto &mesh=next->meshes[m];
            const auto &geometry=*mesh.source_geometry;
            const auto vertex=geometry.vertex(geometry.count-1);
            checksum=(checksum^bits(vertex.local[0]))*0x100000001b3ull;
            checksum+=bits(geometry.normal_rows().back().residual);
            if(mesh.input_words)checksum+=next->authored_input(m)->at(mesh.input_words-1)[0];
        }
        const auto consumed=cpu_now();
        if(!i)cold_us=double(consumed-begin)/1000.;
        if(i>=8) {
            prepare.push_back(double(prepared-begin)/1000.);
            consume.push_back(double(consumed-prepared)/1000.);
            total.push_back(double(consumed-begin)/1000.);
        }
    }
    std::sort(prepare.begin(),prepare.end());std::sort(consume.begin(),consume.end());std::sort(total.begin(),total.end());
    std::printf("HIP_PREPARE mode=%s triangles=%zu meshes=%zu samples=%u admission_cpu_us=%.3f cold_cpu_us=%.3f prepare_cpu_median_us=%.3f consume_cpu_median_us=%.3f total_cpu_median_us=%.3f checksum=%llu\n",
        mode.c_str(),chunk.frozen->triangles.size(),meshes,samples,admission_us,cold_us,prepare[samples/2],consume[samples/2],total[samples/2],
        static_cast<unsigned long long>(checksum));
    return 0;
} catch(const std::exception &error) {
    std::fprintf(stderr,"%s\n",error.what());return 1;
}
