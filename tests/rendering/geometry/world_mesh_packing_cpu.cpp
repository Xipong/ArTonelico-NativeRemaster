#include "world_mesh_packing.hpp"

#include <cassert>

namespace {
namespace source = ps2::scene_source;
using namespace ps2::renderer::gpu::hw;
using Topology=source::WorldTopology;

struct ReferencePack {
    WorldMeshPack mesh;
    std::vector<std::uint32_t> storage;
    explicit ReferencePack(const source::WorldGeometry &input)
        :mesh(input),storage(mesh.size(),0xfedd7654) {
        mesh.assign(storage);
        mesh.pack();
    }
};

source::WorldGeometry geometry(Topology topology,unsigned count) {
    source::WorldGeometry shape;
    shape.topology=topology;
    shape.revision=1;shape.count=count;
    shape.vertices.resize(count);
    shape.guard_count=2;
    shape.guard_previous={{{-4.f,5.f,9.f,1.f},{-5.f,9.f,7.f,1.f}}};
    for(unsigned i=0;i<count;++i) {
        auto &v=shape.vertices[i];
        v.local={float(i),4.f-float(i),float(i)*2.f,1.f};
        v.uv={float(i)*3.f,0.5f};
        v.normal={1.f,2.f,3.f,4.f};
        v.extra={2.f,3.f,4.f,float(i)+0.25f};
        v.rgba=(32u+i)<<24;
    }
    return shape;
}

void shader_payload() {
    auto shape=geometry(Topology::points,3);
    shape.vertices[1].normal_residual=0.25f;
    shape.vertices[1].normal_prefix={0.25f,0.5f,0.f,0.f};
    shape.vertices[2].local[3]=2.f;
    shape.vertices[2].fog=-1.f;
    const ReferencePack payload(shape);
    const auto &packed=payload.mesh;
    const auto &m=packed.traits;
    assert(m.metadata_words==115 && m.arity==6 && m.normal_prefix && !m.byte_fog && !m.unit_w);
    assert(m.alpha_min==32 && m.alpha_max==34 && m.model_alpha_min==0.25f && m.model_alpha_max==2.25f);
    assert((m.bounds==std::array<source::Vector,2>{{{0.f,2.f,0.f,1.f},{2.f,4.f,4.f,1.f}}}));
    const auto value=[&](unsigned at) { return std::bit_cast<float>(packed.words()[at]); };
    assert(value(7)==1.f && value(11)==2.f && value(12)==-4.f && value(16)==-5.f);
    assert(value(25)==2.f && value(47)==1.25f && value(65)==0.5f && value(87)==-1.f);
    assert(value(91)==0.25f && value(99)==0.25f && value(100)==0.5f && value(113)==0.f);
    assert(packed.words()[82]==34u<<24);
    const auto kind=unsigned(shape.topology);
    const std::array expected{0u,0u,0u,3u,4u,kind, 1u,1u,1u,0u,3u,kind, 2u,2u,2u,1u,0u,kind};
    assert(std::ranges::equal(packed.words().subspan(m.metadata_words),expected));
    const std::array indices{0u,1u,2u,1u,3u,2u, 0u,1u,2u,1u,3u,2u, 0u,1u,2u,1u,3u,2u};
    assert(packed.vertex_count()==indices.size());
    for(unsigned i=0;i<indices.size();++i)
        assert(world_source_index(world_index_pattern(shape.topology),i)==indices[i]);
}

void source_topologies() {
    const auto indices=[](Topology topology,unsigned count) {
        const auto shape=geometry(topology,count);
        const ReferencePack payload(shape);
        std::vector<std::uint32_t> values(payload.mesh.vertex_count());
        for(unsigned i=0;i<values.size();++i)values[i]=world_source_index(world_index_pattern(topology),i);
        return values;
    };
    assert((indices(Topology::triangles,6)==std::vector{0u,1u,2u,3u,4u,5u}));
    assert((indices(Topology::fan,5)==std::vector{0u,1u,2u,0u,2u,3u,0u,3u,4u}));
    const auto shape=geometry(Topology::strip,4);
    const ReferencePack strip(shape);
    assert(std::ranges::equal(indices(Topology::strip,4),std::array{0u,1u,2u,1u,2u,3u}));
    assert(strip.mesh.words()[strip.mesh.traits.metadata_words+11]==(unsigned(Topology::strip)|256u));
    const auto quad=std::vector{0u,1u,2u,1u,3u,2u,0u,1u,2u,1u,3u,2u};
    assert(indices(Topology::lines,4)==quad && indices(Topology::line_strip,3)==quad &&
           indices(Topology::rectangle,4)==quad);
}

void independent_cold_meshes() {
    std::vector<source::WorldGeometry> geometry_pages;
    for(unsigned i=0;i<224;++i) {
        auto shape=geometry(i%2 ? Topology::strip : Topology::rectangle,48+2*(i%5));
        shape.vertices.front().extra[3]=float(i);
        geometry_pages.push_back(std::move(shape));
    }
    std::vector<const source::WorldGeometry *> geometries;
    for(const auto &page:geometry_pages)geometries.push_back(&page);
    WorldMeshPacking packing;
    std::vector<WorldMeshPack> batch;
    batch.reserve(geometries.size());
    for(unsigned round=0;round<6;++round) {
        std::ranges::rotate(geometries,geometries.begin()+35);
        batch.clear();
        std::size_t words=0;
        for(const auto *geometry:geometries) {
            batch.emplace_back(*geometry);
            words+=batch.back().size();
        }
        std::vector<std::uint32_t> page(words,0xbeef127f);
        packing.prepare(batch,page);
        for(unsigned i=0;i<geometries.size();++i) {
            const ReferencePack image(*geometries[i]);
            assert(std::ranges::equal(image.mesh.words(),batch[i].words()) &&
                   image.mesh.vertex_count()==batch[i].vertex_count() &&
                   image.mesh.traits==batch[i].traits);
        }
    }
}
}

int main() {
    shader_payload();
    source_topologies();
    independent_cold_meshes();
}
