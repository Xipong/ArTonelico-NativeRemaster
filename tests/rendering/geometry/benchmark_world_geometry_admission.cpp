// Compare CPU classification and first-consumer packing, excluding Vulkan.
// Baseline/candidate headers are extracted by run_world_geometry_admission_benchmark.py.
#include "at1_scene_source.hpp"
#define hw baseline_hw
#include "baseline.hpp"
#undef hw
#define hw candidate_hw
#include "candidate.hpp"
#undef hw
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <string_view>

namespace source=ps2::scene_source;
using Baseline=ps2::renderer::gpu::baseline_hw::WorldMeshPack;
using Candidate=ps2::renderer::gpu::candidate_hw::WorldMeshPack;
static volatile std::uint64_t observed{};
std::uint64_t clock_ns() {
    timespec stamp{};
    if(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&stamp))std::abort();
    return std::uint64_t(stamp.tv_sec)*1'000'000'000+stamp.tv_nsec;
}
std::uint64_t mix(std::uint64_t digest,std::uint32_t word) {
    return (digest^word)*1099511628211ull;
}
template<class Traits>
std::uint64_t traits_digest(std::uint64_t hash,const Traits &t) {
    for(auto value:{unsigned(t.unit_w),t.arity,t.source_count,t.rigid_triangles,unsigned(t.remapped_triangles),
            unsigned(t.rectangle_pair),unsigned(t.uniform_rgba),unsigned(t.finite_depth_positions),
            unsigned(t.byte_fog),t.alpha_min,t.alpha_max,std::bit_cast<unsigned>(t.model_alpha_min),
            std::bit_cast<unsigned>(t.model_alpha_max)})hash=mix(hash,value);
    for(const auto &row:t.bounds)for(float value:row)hash=mix(hash,std::bit_cast<unsigned>(value));
    return hash;
}
source::WorldGeometry geometry(unsigned count,unsigned variant,bool view) {
    source::WorldGeometry g;
    g.revision=variant+1;g.count=count;
    g.topology=count==4 ? source::WorldTopology::strip : source::WorldTopology::triangles;
    g.vertices.resize(count);
    for(unsigned i=0;i<count;++i) {
        auto &v=g.vertices[i];
        const auto corner=count==4 ? i : i%3;
        const auto group=count==4 ? 0 : i/3;
        v.local={float(group*3+(corner&1))+variant*.03125f,float((corner>>1)&1),float(group%7),1.f};
        v.normal={float(i%3)*.25f,float(i%7)*.125f,1.f,0.f};
        v.extra={float(i%16),float(i%17),float(i%19),128.f-float(i%8)};
        v.uv={float(i%11)*.125f,float(i%13)*.25f};v.q=1.f;v.uv_w=.125f;
        v.rgba=count==4 ? 0x80808080u : (128u-(i%8))<<24|((i+variant)*123457u&0xffffffu);
        v.fog=255.f-float(i%8);
    }
    if(view) {
        auto table=std::make_shared<const std::vector<source::WorldVertex>>(std::move(g.vertices));
        auto appearance=std::make_shared<std::vector<std::uint32_t>>(count);
        std::iota(appearance->begin(),appearance->end(),0u);
        std::ranges::reverse(*appearance);
        g.vertex_view=std::make_shared<const source::WorldGeometry::VertexView>(table,true,0,count,false,nullptr,appearance);
        g.source_vertices_valid=true;
    }
    return g;
}

template<class Pack,bool Baseline>
__attribute__((noinline)) void prepare(const source::WorldGeometry &g,std::span<std::uint32_t> words,bool visible) {
    Pack pack(g);
    if(Baseline || visible)pack.pack(words.first(pack.size()));
    asm volatile("" : : "g"(&pack),"g"(words.data()) : "memory");
}
template<class Pack,bool Baseline>
std::array<std::uint64_t,2> verify(const std::vector<source::WorldGeometry> &inputs,
        std::span<std::uint32_t> words,bool visible) {
    std::uint64_t a=1469598103934665603ull,b=a;
    for(const auto &g:inputs) {
        Pack pack(g);
        if(Baseline || visible)pack.pack(words);
        a=traits_digest(a,pack.traits);
        if(visible)for(auto word:words)b=mix(b,word);
    }
    return {a,b};
}
template<class Pack,bool Baseline>
double measure(const std::vector<source::WorldGeometry> &inputs,std::span<std::uint32_t> words,bool visible,unsigned iterations) {
    for(unsigned i=0;i<1024;++i)prepare<Pack,Baseline>(inputs[i%inputs.size()],words,visible);
    const auto begin=clock_ns();
    for(unsigned i=0;i<iterations;++i)prepare<Pack,Baseline>(inputs[i%inputs.size()],words,visible);
    return double(clock_ns()-begin)/iterations;
}

unsigned semantic_cases() {
    unsigned cases=0;
    for(unsigned kind=0;kind<7;++kind)for(unsigned guard=0;guard<3;++guard)
        for(bool view:{false,true})for(unsigned variant=0;variant<8;++variant) {
            const auto topology=source::WorldTopology(kind);
            const auto count=kind==3 ? 12u : (variant%2 ? 8u : 4u);
            auto g=geometry(count,variant,false);
            g.topology=topology;g.guard_count=guard;
            g.guard_previous={source::Vector{-4,2,3,1},source::Vector{2,-4,3,1}};
            for(unsigned i=0;i<count;++i) {
                auto &v=g.vertices[i];
                if(variant&1u) {
                    v.local[2]=i%2 ? -0.f : 0.f;
                    if(i%4==1)v.local=g.vertices[i-1].local;
                }
                if(variant&2u) {
                    v.local[3]=i%2 ? 1.f : .5f;
                    v.extra[3]=i%2 ? -0.f : 0.f;
                }
                if(variant&4u)v.local[2]=std::bit_cast<float>(1u);
            }
            if(view) {
                g.vertices.push_back(g.vertices[0]);g.vertices.push_back(g.vertices[1]);
                auto table=std::make_shared<const std::vector<source::WorldVertex>>(std::move(g.vertices));
                auto positions=std::make_shared<std::vector<std::uint32_t>>(count+2);
                auto appearance=std::make_shared<std::vector<std::uint32_t>>(count+2);
                std::iota(positions->begin(),positions->end(),0u);
                std::iota(appearance->begin(),appearance->end(),0u);
                std::ranges::reverse(*appearance);
                g.vertex_view=std::make_shared<const source::WorldGeometry::VertexView>(
                    table,true,2,count,true,positions,appearance);
                for(unsigned i=0;i<guard;++i)g.guard_sources[i]={g.vertex_view,count-1-i};
            }
            Baseline a(g);Candidate b(g);
            std::vector<std::uint32_t> expected(a.size()),actual(b.size());
            a.pack(expected);
            if(traits_digest(0,a.traits)!=traits_digest(0,b.traits))std::abort();
            b.pack(actual);
            if(expected!=actual || traits_digest(0,a.traits)!=traits_digest(0,b.traits))std::abort();
            ++cases;
        }
    return cases;
}
int main(int argc,char **argv) {
    if(argc==2 && std::string_view(argv[1])=="verify") {
        std::printf("{\"semantic_cases\":%u}\n",semantic_cases());return 0;
    }
    if(argc!=4)return 2;
    const auto count=unsigned(std::strtoul(argv[1],nullptr,10));
    const bool view=std::string_view(argv[2])=="view";
    const bool visible=std::string_view(argv[3])=="visible";
    std::vector<source::WorldGeometry> inputs;
    for(unsigned i=0;i<64;++i)inputs.push_back(geometry(count,i,view));
    Baseline extent(inputs.front());
    std::vector<std::uint32_t> words(extent.size());
    const auto a=verify<Baseline,true>(inputs,words,visible),b=verify<Candidate,false>(inputs,words,visible);
    if(a!=b)std::abort();
    observed=a[0]^a[1];
    const auto iterations=std::max(4096u,2'000'000u/count);
    std::array<double,7> baseline{},candidate{};
    for(unsigned i=0;i<baseline.size();++i) {
        if(i%2==0) {
            baseline[i]=measure<Baseline,true>(inputs,words,visible,iterations);
            candidate[i]=measure<Candidate,false>(inputs,words,visible,iterations);
        } else {
            candidate[i]=measure<Candidate,false>(inputs,words,visible,iterations);
            baseline[i]=measure<Baseline,true>(inputs,words,visible,iterations);
        }
    }
    std::printf("{\"vertices\":%u,\"storage\":\"%s\",\"consumer\":\"%s\",\"iterations\":%u,"
        "\"traits_digest\":\"%016llx\",\"words_digest\":\"%016llx\",\"packed_bytes\":%zu,\"baseline\":[",
        count,view?"view":"owned",visible?"visible":"hidden",iterations,
        (unsigned long long)a[0],(unsigned long long)a[1],words.size()*4);
    for(unsigned i=0;i<baseline.size();++i)std::printf("%s%.6f",i?",":"",baseline[i]);
    std::printf("],\"candidate\":[");
    for(unsigned i=0;i<candidate.size();++i)std::printf("%s%.6f",i?",":"",candidate[i]);
    std::puts("]}");
}
