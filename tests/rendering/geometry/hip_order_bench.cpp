// CPU boundary probe: exact HiP triangle ordering, with unchanged source topology.
// Build with -O2 -std=c++20 -mavx2 -ffp-contract=off and the native/runtime/engine includes.
#include "at1_hip_scene.hpp"
#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>

using namespace ps2;

int main(int argc,char **argv) try {
    if(argc!=4)throw std::runtime_error("arguments: grid side, samples, shared|disjoint|flat|pan");
    const unsigned side=std::stoul(argv[1]),samples=std::stoul(argv[2]);
    const std::string mode=argv[3];
    if(side<2 || side>512 || samples<2 || samples>10000 ||
       (mode!="shared" && mode!="disjoint" && mode!="flat" && mode!="pan"))
        throw std::runtime_error("invalid HiP ordering benchmark input");
    auto source=std::make_shared<hip_scene::OrderedSource>();
    auto vertices=std::make_shared<hip_scene::OrderedSource::VertexView::Table>();
    auto order=std::make_shared<hip_scene::OrderedSource::VertexView::Order>();
    for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x) {
        scene_source::WorldVertex vertex{};
        vertex.local={float(x),float(y),float((x*313+y*1437)%101),1.f};
        vertices->push_back(vertex);
    }
    for(unsigned y=0;y+1<side;++y)for(unsigned x=0;x+1<side;++x) {
        const auto first=y*side+x;
        source->triangles.push_back({first,first+1,first+side});
        source->triangles.push_back({first+1,first+side+1,first+side});
    }
    if(mode=="disjoint") {
        auto independent=std::make_shared<hip_scene::OrderedSource::VertexView::Table>();
        for(auto &triangle:source->triangles)for(auto &index:triangle) {
            auto vertex=(*vertices)[index];
            vertex.local[2]+=float(independent->size())*.0001f;
            index=unsigned(independent->size());
            independent->push_back(vertex);
        }
        vertices=std::move(independent);
    }
    for(const auto &triangle:source->triangles)order->insert(order->end(),triangle.begin(),triangle.end());
    source->vertices=vertices;source->authored=order;
    const auto bits=[](float f){return std::bit_cast<unsigned>(f);};
    const auto cpu_now=[] {
        timespec t{};
        if(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t))throw std::runtime_error("thread CPU clock");
        return t.tv_sec*1'000'000'000LL+t.tv_nsec;
    };
    std::vector<double> cpu,wall;
    std::uint64_t checksum=0;
    constexpr unsigned warmup=8;
    std::shared_ptr<const hip_scene::OrderedDepthRow> previous;
    for(unsigned i=0;i<samples+warmup;++i) {
        const hip_scene::DepthRow row{bits(.25f),bits(.75f),bits(.25f),bits(float(i))};
        auto depth=std::make_shared<const hip_scene::OrderedDepthRow>(source,row,previous.get());
        const auto cpu_start=cpu_now();
        const auto start=std::chrono::steady_clock::now();
        const auto result=depth->order(bits(float(i+2*side)),bits(mode=="flat" ? 0.f : -16.f));
        const auto wall_us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
        const auto cpu_us=double(cpu_now()-cpu_start)/1000.;
        if(mode=="pan")previous=std::move(depth);
        if(i>=warmup) {cpu.push_back(cpu_us);wall.push_back(wall_us);}
        for(const auto index:result)checksum=(checksum^index)*0x100000001b3ull;
    }
    std::sort(cpu.begin(),cpu.end());std::sort(wall.begin(),wall.end());
    std::printf("HIP_ORDER mode=%s triangles=%zu samples=%u cpu_median_us=%.3f wall_median_us=%.3f checksum=%llu\n",
        mode.c_str(),source->triangles.size(),samples,cpu[samples/2],wall[samples/2],
        static_cast<unsigned long long>(checksum));
    return 0;
} catch(const std::exception &error) {
    std::fprintf(stderr,"%s\n",error.what());return 1;
}
