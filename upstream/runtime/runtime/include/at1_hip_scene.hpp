#ifndef PS2_AT1_HIP_SCENE_HPP
#define PS2_AT1_HIP_SCENE_HPP
// Authored HiP Shape resources, before SDK command lists and VIF assembly.
// The four planar streams and their source material records remain immutable
// until the existing RAM write boundary marks their allocation dirty.
#include "at1_geometry.hpp"
#include "at1_field_camera.hpp"
#include "at1_hip_game_pose.hpp"
#include "at1_hip_uv_input.hpp"
#include "at1_repeat_surface.hpp"
#include "at1_world_uv_endpoint.hpp"
#include "at1_hip_textures.hpp"
#include "at1_graphics_boot_source.hpp"
#include "at1_model_collection.hpp"
#include "at1_depth_buckets.hpp"
#include "ps2/generated.hpp"
#include "ps2/fpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include <cstdio>
#include <limits>
#include <map>
#include <iterator>
#include <optional>
#include <stdexcept>

namespace ps2::hip_scene {
inline unsigned physical(unsigned address) noexcept {return address&0x1fffffffu;}
inline unsigned source_address(unsigned address,std::size_t bytes) {
    address=physical(address);
    if(address<16 || address>kRamSize || bytes>kRamSize-address)
        throw std::runtime_error("HiP source resource exceeds its RAM allocation");
    return address;
}
inline std::span<const std::uint8_t> source(unsigned address,std::size_t bytes) {
    return {ram_access_range(source_address(address,bytes),bytes),bytes};
}
template<class T> inline T read(unsigned address) {
    const auto bytes=source(address,sizeof(T));T value;
    std::memcpy(&value,bytes.data(),sizeof(value));return value;
}
inline unsigned pointer(unsigned address) {return physical(read<std::uint32_t>(address));}
inline unsigned advance(unsigned address,std::uint64_t bytes) {
    const auto at=physical(address);
    if(bytes>kRamSize || at>kRamSize-bytes)
        throw std::runtime_error("HiP source record extent is invalid");
    return at+unsigned(bytes);
}
inline unsigned next_record(unsigned address) {
    return advance(address,16ull+4ull*read<std::uint32_t>(address+4));
}
inline unsigned block(unsigned chunk,unsigned index) {
    const auto count=read<std::uint32_t>(chunk+12);
    if(index>=count)throw std::runtime_error("HiP part selector exceeds Shape source");
    auto at=advance(chunk,16);
    for(unsigned i=0;i<index;++i)at=next_record(at);
    return at;
}
inline unsigned first_mesh(unsigned section) {
    // 0x33B888: the high bits of the second span are material flags.
    const auto header=advance(section,16);
    return advance(header,16ull*(2ull+read<std::uint32_t>(header+12)+
        (read<std::uint16_t>(header+16)&0x7fffu)));
}
inline unsigned next_section(unsigned section) {
    auto at=first_mesh(section);
    for(unsigned i=0,n=read<std::uint32_t>(section+4);i<n;++i)at=next_record(at);
    return at;
}
// Decode straight into the owning table. Ordered sections concatenate all
// their meshes before publishing a single immutable vertex source.
inline unsigned append_vertices(std::vector<scene_source::WorldVertex> &vertices,bool &valid,
                                unsigned descriptor,unsigned shape,unsigned part,unsigned section) {
    descriptor=physical(descriptor);
    if(descriptor<16)throw std::runtime_error("HiP source resource exceeds its RAM allocation");
    const auto [words,flags,count]=read<std::array<std::uint32_t,3>>(advance(descriptor,4));
    if(count>(1u<<20) || count>(kRamSize-16)/64)
        throw std::runtime_error("HiP vertex count is invalid");
    if(words!=16u*count) {
        char message[200];
        std::snprintf(message,sizeof(message),
            "HiP planar geometry extent disagrees with its descriptor: "
            "shape=0x%08x part=0x%08x section=0x%08x descriptor=0x%08x [%08x %08x %08x %08x]",
            shape,part,section,descriptor,read<std::uint32_t>(descriptor),words,flags,count);
        throw std::runtime_error(message);
    }
    const auto input=source(advance(descriptor,16),64u*count);
    const auto first=vertices.size();
    vertices.resize(first+count);
    for(unsigned i=0;i<count;++i) {
        auto &vertex=vertices[first+i];
        const auto position=input.data()+16*i;
        std::memcpy(vertex.local.data(),position,16);
        std::memcpy(vertex.normal.data(),position+16*count,16);
        std::memcpy(vertex.uv.data(),position+32*count,8);
        std::memcpy(&vertex.q,position+32*count+8,4);
        std::memcpy(&vertex.uv_w,position+32*count+12,4);
        std::memcpy(vertex.extra.data(),position+48*count,16);
        vertex.rgba=0x80808080u;
        valid &= scene_source::valid_vertex(vertex);
    }
    return flags;
}
inline std::shared_ptr<const scene_source::WorldGeometry> geometry(
    unsigned descriptor,unsigned shape=0,unsigned part=0,unsigned section=0) {
    auto result=std::make_shared<scene_source::WorldGeometry>(nullptr);
    result->source_vertices_valid=true;
    const auto flags=append_vertices(result->vertices,result->source_vertices_valid,descriptor,shape,part,section);
    result->count=unsigned(result->vertices.size());
    result->topology=scene_source::WorldTopology(flags&7u);
    return result;
}

// Source records encode material fields with retail numeric selectors.
// The material reader converts its frozen record into one set of explicit values.
inline void material_field(scene_source::WorldMaterial &material,unsigned field,std::uint64_t value) {
    using V=scene_source::WorldMaterialValues;
    using C=scene_source::WorldMaterialContext;
    auto &v=material.values;
    const auto global=[&](V::Field bit,std::uint64_t &target) {v.fields|=bit;target=value;};
    const auto context=[&](unsigned index,C::Field bit,std::uint64_t C::*target) {
        auto &c=v.contexts[index];c.fields|=bit;c.*target=value;
    };
    switch(field) {
    case 0x00:v.second_context=(value&(1u<<9))!=0;break;
    case 0x06:case 0x07:case 0x16:case 0x17: {
        const bool full=field<0x10;
        auto &c=v.contexts[field&1u];
        const auto mask=scene_source::material_texture_fields&(full ? ~0ull : 0xffffffe003f00000ull);
        c.overlay_texture(value,mask,full);break;
    }
    case 0x08:case 0x09:context(field&1u,C::clamp,&C::clamp_value);break;
    case 0x14:case 0x15:context(field&1u,C::filter,&C::filter_value);break;
    case 0x18:case 0x19:context(field&1u,C::origin,&C::origin_value);break;
    case 0x22:global(V::scan_mask,v.scan_mask_value);break;
    case 0x34:case 0x35:v.contexts[field&1u].fields|=C::first_mips;break;
    case 0x36:case 0x37:v.contexts[field&1u].fields|=C::second_mips;break;
    case 0x3b:global(V::texture_alpha,v.texture_alpha_value);break;
    case 0x3d:global(V::fog_color,v.fog_color_value);break;
    case 0x40:case 0x41:context(field&1u,C::scissor,&C::scissor_value);break;
    case 0x42:case 0x43:context(field&1u,C::blend,&C::blend_value);break;
    case 0x44:global(V::dither_matrix,v.dither_matrix_value);break;
    case 0x45:global(V::dither,v.dither_value);break;
    case 0x46:global(V::color_clamp,v.color_clamp_value);break;
    case 0x47:case 0x48:context(field-0x47,C::test,&C::test_value);break;
    case 0x49:global(V::alpha_blend,v.alpha_blend_value);break;
    case 0x4a:case 0x4b:context(field&1u,C::force_alpha,&C::force_alpha_value);break;
    case 0x4c:case 0x4d:
        value&=0xffffffff3f000000ull;context(field&1u,C::color_policy,&C::color_value);break;
    case 0x4e:case 0x4f:
        value&=0x000000010f000000ull;context(field&1u,C::depth_policy,&C::depth_value);break;
    // Vertices own color, UV, STQ and fog. The image binding owns the palette row.
    case 0x01:case 0x02:case 0x03:case 0x0a:case 0x1a:case 0x1b:case 0x1c:break;
    case 0x0f:case 0x3f:case 0x7f:break; // source padding and obsolete upload-cache flush
    default:throw std::runtime_error("HiP material contains a non-material source operation");
    }
}
inline void decode_material(scene_source::WorldMaterial &material,std::span<const std::uint8_t> input) {
    const auto word=[&]<class T>(std::size_t offset) {
        if(offset>input.size() || sizeof(T)>input.size()-offset)
            throw std::runtime_error("HiP material extent is invalid");
        T value;std::memcpy(&value,input.data()+offset,sizeof(T));return value;
    };
    const auto lo=word.template operator()<std::uint64_t>(0),regs=word.template operator()<std::uint64_t>(8);
    const auto loops=unsigned(lo&0x7fff),mode=unsigned((lo>>58)&3),nreg=unsigned((lo>>60)&15u);
    const auto stride=nreg ? nreg : 16u;
    if((lo>>46)&1u)material_field(material,0,(lo>>47)&0x7ffu);
    if(mode>1)throw std::runtime_error("HiP material contains an image transfer");
    for(unsigned i=0;i<loops*stride;++i) {
        const auto reg=unsigned((regs>>(4*(i%stride)))&15u);
        if(reg==15)continue;
        const auto at=16u+std::size_t(i)*(mode==0 ? 16u : 8u);
        const auto value=word.template operator()<std::uint64_t>(at);
        if(mode==1) {
            if(reg==14)throw std::runtime_error("Invalid HiP material register-list descriptor");
            material_field(material,reg,value);
        } else if(reg==14) {
            material_field(material,unsigned(word.template operator()<std::uint64_t>(at+8)),value);
        } else if(reg==1) {
            continue; // Packed vertex color is already part of the geometry.
        } else if(reg==0 || reg==6 || reg==7 || reg==8 || reg==9) {
            material_field(material,reg,value);
        } else {
            throw std::runtime_error("HiP material contains a per-vertex attribute");
        }
    }
}
// A section's authored candidate is immutable after resolving its selected
// resource. Keep the exact source leases that can change that choice, separate
// from pose data and the geometry owner's layout/vertex leases.
struct MaterialInputs {
    struct Texture {
        unsigned address{};
        std::uint64_t revision{};
    };
    // Section and Shape selectors, plus up to two selected material records.
    std::array<at1_geometry::WorldResources::InputSnapshot,4> sources{};
    std::shared_ptr<const at1_geometry::WorldResources::InputChange> index_layout;
    std::array<Texture,2> textures{};
    unsigned source_count{},texture_count{};
    std::uint64_t bindings=hip_textures::material_binding_revision;

    void watch(const std::shared_ptr<const at1_geometry::WorldResources::InputRevision> &revision) {
        sources[source_count++]=at1_geometry::WorldResources::InputSnapshot(revision);
    }
    void watch(unsigned address,unsigned bytes) {
        watch(at1_geometry::world_resources.watch_input<MaterialInputs>(address,bytes));
    }
    const hip_textures::Material *texture(unsigned address) {
        const auto *binding=hip_textures::material(address);
        textures[texture_count++]={address,binding ? binding->revision : 0};
        return binding;
    }
    bool unchanged() {
        if (!source_count || (index_layout && index_layout->pending)) return false;
        for(unsigned i=0;i<source_count;++i)if(sources[i].changed())return false;
        if (bindings!=hip_textures::material_binding_revision) {
            for (unsigned i=0;i<texture_count;++i) {
                const auto &source=textures[i];
                const auto *binding=hip_textures::material(source.address);
                if ((binding ? binding->revision : 0)!=source.revision) return false;
            }
            bindings=hip_textures::material_binding_revision;
        }
        return true;
    }
};
inline scene_source::WorldMaterialLease material(unsigned address,
        scene_source::WorldMaterialLease parent={},MaterialInputs *inputs=nullptr) {
    address=physical(address);
    const auto tag=read<std::uint64_t>(address);
    const auto loops=unsigned(tag&0x7fff),nreg=unsigned((tag>>60)&15u),mode=unsigned((tag>>58)&3u);
    const auto values=std::uint64_t(loops)*(nreg ? nreg : 16u);
    if(mode>1 || values>32768)
        throw std::runtime_error("HiP material record is invalid");
    const auto bytes=16u+unsigned(mode==0 ? values*16 : ((values+1)/2)*16);
    if (inputs) inputs->watch(address,bytes);
    if(!loops && !((tag>>46)&1))return parent;
    source_address(address,bytes);
    const auto *binding=inputs ? inputs->texture(address) : hip_textures::material(address);
    const auto frozen=binding ? std::optional(*binding) : std::nullopt;
    return at1_geometry::world_resources.get_material(address,bytes,
        [=]{return source(address,bytes);},
        [frozen](scene_source::WorldMaterial &out,std::span<const std::uint8_t> input) {
            decode_material(out,input);
            if(frozen)hip_textures::apply(*frozen,out);
        },std::move(parent),binding ? binding->revision : 0);
}
inline scene_source::WorldMaterialLease texture_material(unsigned address,
        MaterialInputs *inputs=nullptr) {
    address=source_address(address,16);
    if (inputs) inputs->watch(address,16);
    const auto *binding=inputs ? inputs->texture(address) : hip_textures::material(address);
    const auto frozen=binding ? std::optional(*binding) : std::nullopt;
    return at1_geometry::world_resources.get_material(address,16,
        [=]{return source(address,16);},
        [frozen](scene_source::WorldMaterial &out,std::span<const std::uint8_t> input) {
            std::uint64_t value,reg;std::memcpy(&value,input.data(),8);std::memcpy(&reg,input.data()+8,8);
            material_field(out,frozen && frozen->plain_record ? 6u : unsigned(reg),value);
            if(frozen)hip_textures::apply(*frozen,out);
        },{},binding ? binding->revision : 1);
}
// A selector needs only the length fields of the traversed records. The
// bytes between them can belong to independent deferred RAM receipts.
struct TextureIndex {
    mutable std::vector<unsigned> records;
    mutable unsigned next{};
    mutable std::shared_ptr<at1_geometry::WorldResources::InputChange> layout;
};
struct IndexedTexture {
    unsigned address{};
    std::shared_ptr<const at1_geometry::WorldResources::InputChange> layout;
};
inline IndexedTexture indexed_texture(unsigned chunk,unsigned index,bool packet) {
    chunk=physical(chunk);
    if(chunk<16 || index>65535)throw std::runtime_error("HiP texture selector is invalid");
    auto &resources=at1_geometry::world_resources;
    const auto first=advance(chunk,16);
    const auto header=[&](unsigned record) {return packet ? record : advance(record,16);};
    const auto width=packet ? 2u : 8u;
    const auto anchor=header(first);
    auto table=resources.get_attachment<TextureIndex>(anchor,unsigned(packet)).first;
    if(!table) {
        if(!resources.watch_input<TextureIndex>(anchor,width))throw std::runtime_error("Invalid HiP texture index header");
        table=resources.get_attachment<TextureIndex>(anchor,unsigned(packet)).first;
    }
    if(!table->layout || table->layout->pending) {
        table->layout=std::make_shared<at1_geometry::WorldResources::InputChange>();
        table->records.clear();table->next=first;
    }
    while(table->records.size()<=index) {
        const auto record=table->next;
        const auto at=header(record);
        if(!resources.watch_input<TextureIndex>(at,width,{},table->layout))
            throw std::runtime_error("Invalid HiP texture index header");
        const auto bytes=packet ? 16ull*(1ull+(read<std::uint16_t>(at)&0x7fffu)) :
            4ull*(8ull+read<std::uint32_t>(at)+read<std::uint32_t>(at+4));
        const auto end=advance(record,bytes);
        table->records.push_back(record);
        table->next=end;
    }
    return {table->records[index],table->layout};
}
inline constexpr unsigned uv_slots=1024,uv_slot_mask=uv_slots-1;
struct Mesh {
    unsigned address{},kind{};
    unsigned batch{},buffer{},attributes{},output_offset{},count_word{};
    unsigned input_words{}; // Nonzero only on the first mesh of an input bank.
    std::shared_ptr<const scene_source::WorldGeometry> geometry;
    std::shared_ptr<const scene_source::WorldGeometry> source_geometry;
    mutable std::shared_ptr<const UvWords> input;
};
enum class UvMode { plain, marker, anchor, animated, count };
inline UvMode uv_mode(unsigned program) noexcept {
    switch(program) {
    case 1:case 2:case 3:case 6:case 9:return UvMode::anchor;
    case 4:return UvMode::marker;
    case 8:return UvMode::animated;
    default:return UvMode::plain;
    }
}
inline constexpr unsigned uv_input_base(bool side) noexcept {return side ? 572u : 120u;}
inline constexpr unsigned uv_sample_address(unsigned phase) noexcept {return (28u+phase)&uv_slot_mask;}
enum class UvSource { incoming, section_coefficient, authored_input, output_header, vertex, anchor, marker };
struct UvProducer {
    UvSource kind{};
    unsigned index{},first{};
};
struct UvTransfer {
    unsigned destination{},count{};
    UvProducer producer;
};
struct UvPlan {
    static constexpr unsigned no_capture=~0u;
    std::vector<unsigned> captures;
    // Compile the immutable traversal once per input bank. A dynamic model
    // updates one pose per span. Settled sections only revisit UV producers.
    struct SectionPlan {
        unsigned first_capture{},past_capture{};
        bool uses_program{};
    };
    std::vector<SectionPlan> sections;
    std::vector<unsigned> capture_rows;
    std::vector<unsigned> runs;
    std::vector<std::optional<UvProducer>> samples; // Bank8 only
    bool has_sample(std::size_t index) const {return !samples.empty() && samples[index].has_value();}
    std::vector<UvTransfer> transfers;
    unsigned capture_count{};
    bool reverse_side{};
};
struct Section {
    unsigned address{},coefficients{},coefficient_count{};
    std::size_t begin{},end{};
};
struct SectionMaterial {
    MaterialInputs inputs;
    scene_source::WorldMaterialLease value;

    const scene_source::WorldMaterialLease &get(unsigned state,unsigned section,
            const std::shared_ptr<const at1_geometry::WorldResources::InputRevision> &shape_input) {
        if (inputs.unchanged()) return value;

        MaterialInputs updated;
        updated.watch(section+8,8);
        scene_source::WorldMaterialLease selected;
        if (read<std::uint32_t>(section+12)) {
            const auto selector=read<std::uint32_t>(section+8);
            updated.watch(shape_input);
            if (const auto packets=pointer(state+8)) {
                auto base=material(section+32,{},&updated);
                const auto indexed=indexed_texture(packets,selector,true);
                updated.index_layout=indexed.layout;
                selected=material(indexed.address,std::move(base),&updated);
            } else if (const auto texture=pointer(state+4)) {
                const auto indexed=indexed_texture(texture,selector,false);
                updated.index_layout=indexed.layout;
                selected=texture_material(indexed.address,&updated);
            }
        }
        inputs=std::move(updated);
        value=std::move(selected);
        return value;
    }
};
struct PartMaterials {
    unsigned state{};
    std::shared_ptr<const at1_geometry::WorldResources::InputRevision> shape_input;
    std::vector<SectionMaterial> sections;

    const scene_source::WorldMaterialLease &get(std::size_t index,unsigned section) {
        return sections[index].get(state,section,shape_input);
    }
};
inline constexpr std::size_t model_batch_limit=at1_geometry::WorldModelMeshes::capacity;
struct Part {
    at1_geometry::WorldResources::SparseInput input;
    std::vector<Mesh> meshes;
    std::shared_ptr<const scene_source::WorldNormalPrefixPlan> normal_plan;
    // Publish just the mesh block a Shape invocation references. Queued draws
    // never retain the source UV plans, mutable bindings or undrawn parts.
    mutable std::vector<std::shared_ptr<const at1_geometry::WorldModelMeshes>> draw_meshes;
    const std::shared_ptr<const at1_geometry::WorldModelMeshes> &draw_block(unsigned ordinal) const {
        const auto block=ordinal/model_batch_limit;
        if(draw_meshes.empty())draw_meshes.resize((meshes.size()+model_batch_limit-1)/model_batch_limit);
        auto &published=draw_meshes[block];
        if(!published) {
            using Block=at1_geometry::WorldModelMeshes;
            std::vector<Block::Mesh> rows;
            const auto first=unsigned(block*model_batch_limit);
            const auto past=std::min(first+model_batch_limit,meshes.size());
            rows.reserve(past-first);
            for(auto i=first;i<past;++i) {
                const auto &m=meshes[i];
                rows.push_back({(std::uint64_t(0x80000000u|m.batch)<<32)|m.address,
                                      m.geometry,m.kind|m.attributes});
            }
            published=std::make_shared<const Block>(first,lifetime,std::move(rows));
        }
        return published;
    }
    std::vector<Section> sections;
    // Depth-only changes keep stream layout and material selectors. The
    // source evaluator owns these caches, never a queued draw or GPU reader.
    struct Layout {
        std::array<std::array<std::optional<UvPlan>,2>,unsigned(UvMode::count)> plans;
        std::vector<PartMaterials> materials;
    };
    std::shared_ptr<Layout> layout;
    explicit Part(const Part *previous=nullptr)
        :layout(previous ? previous->layout : std::make_shared<Layout>()) {}
    // A later bank usually overwrites the entire group before anyone
    // samples it. Build a lease only for surviving transfers and Bank8
    // dependencies. Like the plan, this cache belongs to the EE evaluator.
    const std::shared_ptr<const UvWords> &authored_input(std::size_t first) const {
        const auto &head=meshes.at(first);
        if(!head.input) {
            auto words=std::make_shared<UvWords>();
            for(auto i=first;words->size()<head.input_words;++i) {
                const auto &mesh=meshes.at(i);
                if(!mesh.source_geometry)continue; // Empty material-only section.
                words->append({mesh.count_word,mesh.kind},{mesh.attributes,0},mesh.source_geometry);
            }
            if(!head.input_words || words->size()!=head.input_words)
                throw std::logic_error("HiP UV bank extent changed");
            head.input=std::move(words);
        }
        return head.input;
    }
    const UvPlan &uv_plan(UvMode mode,bool bank) const;
    unsigned capacity{};
    // The part is the source allocation owner. Authored children retain only
    // native values; the parent alone observes RAM and owns its source bytes.
    std::vector<std::pair<unsigned,std::shared_ptr<const scene_source::WorldGeometry>>> authored;
    std::uint64_t lifetime{};
};

// Model types 1 and 2 have ordered triangles within each authored section.
// The original renderer copied those triangles into a second Shape allocation.
// Keep the decoded streams once and express the two independent source orders
// directly. Some materials keep UV and color in their authored slot order.
using VertexIndex = std::uint32_t;
using Triangle = std::array<VertexIndex,3>;
using DepthRow = std::array<std::uint32_t,4>;
// Checkpoints store the same source inputs as live shapes. Only an index
// reader needs the projected endpoints.
struct OrderBounds {
    DepthRow row{};
    at1_model_collection::Bounds bounds;
    bool operator==(const OrderBounds &) const = default;

    auto projected() const {
        auto low=at1_model_transform::dot(row,bounds.lower),high=low;
        for(unsigned i=1;i<9;++i) {
            const auto depth=at1_model_transform::dot(row,i==8 ? bounds.center : bounds.corner(i));
            low=fp::vu_min(low,depth);high=fp::vu_max(high,depth);
        }
        return std::pair{low,high};
    }
};
struct OrderBuckets {
    const OrderBounds input;
    struct Parameters {std::uint32_t upper,scale;};
    scene_source::DeferredResult<Parameters> parameters;
    explicit OrderBuckets(const OrderBounds &source):input(source) {}
    bool known_flat(const Parameters *known) const {
        if(known)return !fp::exponent(known->scale);
        // The spatial terms flush to zero. A constant homogeneous term
        // then gives the same depth key for every corner and the center.
        const auto &row=input.row;
        if(fp::exponent(row[0]|row[1]|row[2]))return false;
        const auto &bounds=input.bounds;
        return !fp::exponent(row[3]) || (bounds.lower[3]==bounds.upper[3] && bounds.lower[3]==bounds.center[3]);
    }
    bool same_order(const OrderBuckets &other) const {
        if(this==&other || input==other.input)return true;
        // Publication must not project new bounds or divide the range.
        // Reuse only what the inputs prove or a reader already resolved.
        const auto *a=parameters.ready(),*b=other.parameters.ready();
        if(known_flat(a) && other.known_flat(b))return true;
        return a && b && input.row==other.input.row && a->upper==b->upper && a->scale==b->scale;
    }
    const Parameters &get() const {
        return parameters.get([&] {
            const auto [lower,upper]=input.projected();
            std::uint32_t status=0;
            const auto scale=fp::key(lower)==fp::key(upper) ? 0u : fp::ee::div(status,
                std::bit_cast<std::uint32_t>(4095.f),fp::ee::sub(status,lower,upper));
            return Parameters{upper,scale};
        });
    }
};
// Immutable source tables are shared by independent projection readers.
// Compact depth positions once, lazily, without taking ownership away from
// the original vertex occurrences or the authored appearance slots.
struct OrderedSource {
    using VertexView=scene_source::WorldGeometry::VertexView;
    std::shared_ptr<const VertexView::Table> vertices;
    std::shared_ptr<const VertexView::Order> authored;
    std::shared_ptr<const scene_source::WorldNormalPrefixPlan::Weight> uniform_weights;
    bool fixed_position_weights{};
    std::vector<Triangle> triangles;
    struct DepthLayout {
        std::vector<VertexIndex> positions;
        std::vector<Triangle> triangles;
    };
    scene_source::DeferredResult<DepthLayout> layout;
    const DepthLayout &depth_layout() const {
        return layout.get([&] {
            DepthLayout result;
            if(vertices->size()<8)return result;
            constexpr VertexIndex unseen=UINT32_MAX;
            std::vector<VertexIndex> remap(vertices->size(),unseen);
            const auto capacity=std::bit_ceil(vertices->size())*2;
            std::vector<VertexIndex> table(capacity,unseen),positions;
            const auto key=[&](auto i){return std::bit_cast<DepthRow>((*vertices)[i].local);};
            for(const auto &triangle:triangles)for(auto i:triangle)if(remap[i]==unseen) {
                const auto signature=key(i);
                std::uint32_t hash=signature[0]^std::rotl(signature[1],7)^std::rotl(signature[2],13)^
                    std::rotl(signature[3],21);
                hash^=hash>>16;hash*=0x7feb352du;hash^=hash>>15;
                auto at=std::size_t(hash)&(capacity-1);
                while(table[at]!=unseen && key(positions[table[at]])!=signature)
                    at=(at+1)&(capacity-1);
                if(table[at]==unseen) {
                    table[at]=VertexIndex(positions.size());
                    positions.push_back(i);
                }
                remap[i]=table[at];
            }
            if(positions.size()*4>vertices->size()*3)return result;
            result.triangles=triangles;
            for(auto &triangle:result.triangles)for(auto &i:triangle)i=remap[i];
            result.positions=std::move(positions);
            return result;
        });
    }
};
struct OrderedDepthRow {
    const std::shared_ptr<const OrderedSource> source;
    const DepthRow row;
    using Depths=std::vector<std::uint32_t>;
    using Projection=scene_source::DeferredResult<Depths>;
    Projection depths;
    std::shared_ptr<const Projection> spatial;

    OrderedDepthRow(std::shared_ptr<const OrderedSource> table,const DepthRow &next,
                    const OrderedDepthRow *previous=nullptr)
        :source(std::move(table)),row(next) {
        // Start retaining XYZ only on a pan. A rotation never pays for a
        // second table and a queued reader cannot pin earlier camera rows.
        if(previous && previous->source==source && std::equal(row.begin(),row.begin()+3,previous->row.begin()))
            spatial=previous->spatial ? previous->spatial : std::make_shared<const Projection>();
    }
    // Rotations compute the full dot product in one walk. On a pan only
    // retain XYZ. The fourth multiply and add still affect bucket ties.
    template<unsigned N>
    Depths project_terms() const {
        const auto &positions=source->depth_layout().positions;
        const auto &vertices=*source->vertices;
        Depths result(positions.empty() ? vertices.size() : positions.size());
        for(unsigned i=0;i<result.size();++i) {
            const auto words=std::bit_cast<DepthRow>(vertices[positions.empty() ? i : positions[i]].local);
            auto z=fp::mul(row[0],words[0]);
            for(unsigned j=1;j<N;++j)z=fp::add(z,fp::mul(row[j],words[j]));
            result[i]=z;
        }
        return result;
    }
    const Depths &project() const {
        return depths.get([&] {
            if(!spatial)return project_terms<4>();
            const auto &base=spatial->get([&] {return project_terms<3>();});
            const auto &positions=source->depth_layout().positions;
            const auto offset=[&](auto i) {
                const auto w=(*source->vertices)[positions.empty() ? i : positions[i]].local[3];
                return fp::mul(row[3],std::bit_cast<std::uint32_t>(w));
            };
            Depths result(base.size());
            if(source->fixed_position_weights && !base.empty()) {
                const auto common=offset(0);
                for(unsigned i=0;i<base.size();++i)result[i]=fp::add(base[i],common);
            } else {
                for(unsigned i=0;i<base.size();++i)result[i]=fp::add(base[i],offset(i));
            }
            return result;
        });
    }
    OrderedSource::VertexView::Order order(std::uint32_t upper,std::uint32_t scale) const {
        const auto &authored=*source->authored;
        if(source->triangles.size()*3>authored.size())
            throw std::logic_error("HiP ordered triangles exceed the authored extent");
        OrderedSource::VertexView::Order result(authored.size());
        // Sorted triangles replace only the complete authored prefix.
        const auto prefix=std::ptrdiff_t(source->triangles.size()*3);
        std::copy(authored.begin()+prefix,authored.end(),result.begin()+prefix);
        auto target=result.begin();
        const auto emit=[&](const Triangle &triangle) {
            *target++=triangle[0];
            *target++=triangle[1];
            *target++=triangle[2];
        };
        if(!fp::exponent(scale)) {
            // Every product flushes to zero. The source prepends all triangles
            // to bucket zero; no projected position can affect that order.
            for(auto triangle=source->triangles.rbegin();triangle!=source->triangles.rend();++triangle)
                emit(*triangle);
            return result;
        }
        const auto &layout=source->depth_layout();
        const auto &values=project();
        const auto &keys=layout.positions.empty() ? source->triangles : layout.triangles;
        std::vector<VertexIndex> links(source->triangles.size());
        // Adjacent triangles often choose the same minimum vertex. Quantize
        // that exact depth once per source position, keeping original ties
        // and EE arithmetic. Sparse/disjoint lists use the direct calculation.
        std::vector<std::uint16_t> buckets(values.size()<keys.size() ? values.size() : 0,UINT16_MAX);
        std::uint32_t status=0;
        const auto quantize=[&](auto minimum) {
            const auto delta=fp::ee::sub(status,minimum,upper);
            const auto scalar=fp::ee::mul(status,delta,scale);
            return std::uint16_t(std::clamp(std::bit_cast<std::int32_t>(fp::cvt_w_s(scalar)),0,4095));
        };
        depth_buckets::prepend_order(links,[&](auto i) {
            const auto &triangle=keys[i];
            if(buckets.empty())return quantize(std::min({values[triangle[0]],values[triangle[1]],values[triangle[2]]},
                [](auto a,auto b){return fp::key(a)<fp::key(b);}));
            const auto vertex=*std::min_element(triangle.begin(),triangle.end(),
                [&](auto a,auto b){return fp::key(values[a])<fp::key(values[b]);});
            auto &bucket=buckets[vertex];
            if(bucket==UINT16_MAX)bucket=quantize(values[vertex]);
            return bucket;
        },[&](auto i) {
            emit(source->triangles[i]);
        });
        return result;
    }
};
struct OrderedSection {
    unsigned address{},descriptor{},flags{};
    bool ordered_appearance{};
    std::vector<scene_source::WorldVertex> vertices;
    std::vector<VertexIndex> authored_order;
    std::vector<Triangle> triangles;
    using VertexView=scene_source::WorldGeometry::VertexView;
    std::shared_ptr<const OrderedSource> frozen;
    std::shared_ptr<const OrderedDepthRow> depth;
    std::shared_ptr<const scene_source::DeferredIndexOrder> frozen_order;
    bool source_vertices_valid{};

    std::size_t logical_count() const noexcept {return frozen ? frozen->authored->size() : authored_order.size();}
    void freeze_vertices(bool validated) {
        auto source=std::make_shared<OrderedSource>();
        // Position/normal follow sorted triangles. Q and UV.W can instead
        // stay in authored slots. Compare the two pairs bitwise, including -0.
        using Weight=scene_source::WorldNormalPrefixPlan::Weight;
        if(!vertices.empty()) {
            const auto &v=vertices.front();
            const Weight first{v.local[3],v.normal[3],v.q,v.uv_w};
            const auto bits=[](float x){return std::bit_cast<std::uint32_t>(x);};
            bool uniform=true;
            source->fixed_position_weights=std::ranges::all_of(vertices,[&](const auto &next) {
                uniform&=bits(next.q)==bits(first[2]) && bits(next.uv_w)==bits(first[3]);
                return bits(next.local[3])==bits(first[0]) && bits(next.normal[3])==bits(first[1]);
            });
            if(source->fixed_position_weights && uniform)source->uniform_weights=std::make_shared<const Weight>(first);
        }
        source->vertices=std::make_shared<const VertexView::Table>(std::move(vertices));
        source->authored=std::make_shared<const VertexView::Order>(std::move(authored_order));
        source->triangles=std::move(triangles);
        frozen=std::move(source);source_vertices_valid=validated;
        depth.reset();frozen_order.reset();
    }
    std::shared_ptr<const VertexView> vertex_window(unsigned first,unsigned count,bool carry) const {
        if(!frozen)throw std::logic_error("HiP ordered source table not frozen");
        return std::make_shared<const VertexView>(frozen->vertices,source_vertices_valid,first,count,carry,
            frozen_order ? nullptr : frozen->authored,ordered_appearance ? nullptr : frozen->authored,
            frozen_order,frozen->uniform_weights);
    }
    bool stable_weights() const {
        return !frozen_order || frozen->uniform_weights || (!ordered_appearance && frozen->fixed_position_weights);
    }
    std::shared_ptr<const VertexView> weight_window(const std::shared_ptr<const VertexView> &view,
                                                    unsigned first,unsigned count,bool carry) const {
        // A prefix can outlive the camera that first requested it. Read
        // slot weights directly without retaining or sorting that camera.
        if(!frozen_order || !stable_weights() || frozen->uniform_weights)return view;
        return std::make_shared<const VertexView>(frozen->vertices,source_vertices_valid,first,count,carry,frozen->authored);
    }
    bool project(const std::shared_ptr<const OrderBuckets> &buckets) {
        if(!frozen)throw std::logic_error("HiP ordered source table not frozen");
        if(frozen->triangles.empty())return false;
        // A single face already in authored order cannot move between
        // slots. Its incomplete tail also stays in place for every camera.
        if(frozen->triangles.size()==1 && frozen->authored->size()>=3 &&
           std::ranges::equal(frozen->triangles.front(),std::span(*frozen->authored).first(3)))return false;
        const auto &row=buckets->input.row;
        if(!depth || depth->source!=frozen || depth->row!=row)
            depth=std::make_shared<const OrderedDepthRow>(frozen,row,depth.get());
        frozen_order=std::make_shared<const scene_source::DeferredIndexOrder>(logical_count(),
            [depth=depth,buckets] {
                const auto [upper,scale]=buckets->get();
                return depth->order(upper,scale);
            });
        return true;
    }
};
struct OrderedPart {
    struct Prepared {
        std::uint64_t revision{};
        std::shared_ptr<const Part> part;
    };
    std::uint64_t revision{1};
    std::vector<OrderedSection> sections;
    std::map<std::uint64_t,Prepared> prepared;
    std::shared_ptr<const OrderBuckets> applied_projection;

    void resolve(const std::shared_ptr<const OrderBuckets> &buckets) {
        if(!applied_projection || !applied_projection->same_order(*buckets)) {
            bool changed=false;
            for(auto &section:sections)changed=section.project(buckets)||changed;
            revision+=unsigned(changed);
        }
        applied_projection=buckets;
    }
};
struct OrderedShape {
    unsigned object{};
    std::uint64_t lifetime{};
    std::vector<OrderedPart> parts;
    std::optional<OrderBounds> bounds;
    std::shared_ptr<const OrderBuckets> buckets;

    void update(OrderBounds next) {
        if(bounds && *bounds==next)return;
        bounds=std::move(next);buckets.reset();
    }
    void update(const at1_model_collection::Bounds &next,const DepthRow &row) {
        update(OrderBounds{row,next});
    }
    OrderedPart &resolve_part(unsigned index) {
        auto &part=parts.at(index);
        if(bounds && (!part.applied_projection || part.applied_projection->input!=*bounds)) {
            if(!buckets)buckets=std::make_shared<const OrderBuckets>(*bounds);
            part.resolve(buckets);
        }
        return part;
    }
};
inline std::map<unsigned,OrderedShape> ordered_shapes;
inline std::map<unsigned,unsigned> ordered_models;

// Look up the already relocated Shape resource in the loaded model file.
// The subtype bytes identify the format; byte 3 of the resource kind
// carries the independent indirect-payload bit.
inline unsigned shape_source_address(unsigned file) {
    const auto count=read<std::uint32_t>(file+12);
    constexpr char shape_tag[]="Shape";
    for(unsigned i=0;i+1<count;++i) {
        const auto entry=advance(file,16ull*(i+1));
        if(std::memcmp(source(entry,sizeof shape_tag).data(),shape_tag,sizeof shape_tag)!=0)continue;
        const auto group=pointer(entry+12);
        const auto kind=read<std::uint64_t>(group);
        constexpr std::uint64_t identity=0x00ffffff00ffff00ull;
        const auto tables=read<std::uint8_t>(group+16);
        const auto chunks=read<std::uint8_t>(group+17);
        for(unsigned j=0;j<chunks;++j) {
            const auto member=advance(group,16ull*(2+tables+j));
            if((read<std::uint64_t>(member)&identity)!=(kind&identity))continue;
            const auto chunk=pointer(member+8);
            if((read<std::uint64_t>(chunk)&identity)!=(kind&identity))
                throw std::runtime_error("HiP Shape resource kind disagrees");
            return (kind&(8ull<<24)) ? pointer(chunk+16) : advance(chunk,16);
        }
        break;
    }
    throw std::runtime_error("HiP model has no Shape source");
}

using at1_model_collection::Bounds;
using at1_model_collection::BoundPoint;

inline void include_bounds(Bounds &bounds,const BoundPoint &lower,const BoundPoint &upper) {
    for(unsigned lane=0;lane<lower.size();++lane) {
        bounds.lower[lane]=fp::vu_min(bounds.lower[lane],lower[lane]);
        bounds.upper[lane]=fp::vu_max(bounds.upper[lane],upper[lane]);
    }
}

inline unsigned authored_count(unsigned address) {
    return unsigned(std::max(0,read<std::int32_t>(address)));
}

inline Bounds decode_model_bounds(unsigned shape,int &credit) {
    Bounds bounds;
    bool seeded=false;
    const auto parts=authored_count(shape+12);
    auto part=advance(shape,16);
    // Keep virtual scheduling at the actual resource return. The descriptor
    // lookup debts are computed from the indexes of the original walks.
    credit+=4+unsigned(parts!=0)+103;
    for(unsigned p=0;p<parts;++p) {
        const auto end=next_record(part);
        const auto sections=authored_count(part+12);
        auto section=advance(part,16);
        unsigned preceding_mesh_steps=0;
        credit+=2+4+7*p+4+unsigned(sections!=0)+9;
        for(unsigned s=0;s<sections;++s) {
            if(section>=end || end-section<48)throw std::runtime_error("HiP bounds section escapes its part");
            const auto meshes=authored_count(section+4);
            auto mesh=first_mesh(section);
            credit+=2+5+unsigned(s!=0)+preceding_mesh_steps+4+2*unsigned(meshes!=0)+5;
            preceding_mesh_steps+=15+2*unsigned(meshes!=0)+8*meshes;
            for(unsigned m=0;m<meshes;++m) {
                if(mesh>=end || end-mesh<16)throw std::runtime_error("HiP bounds mesh escapes its part");
                const auto next=next_record(mesh);
                if(next>end)throw std::runtime_error("HiP bounds mesh extends past its part");
                const auto count=authored_count(mesh+12);
                const auto positions=advance(mesh,16);
                if(std::uint64_t(count)*16>next-positions)
                    throw std::runtime_error("HiP bounds vertices extend past their descriptor");
                credit+=2+11+unsigned(m!=0)+7*m+3+5;
                if(!seeded) {
                    bounds.lower=bounds.upper=read<BoundPoint>(positions);
                    seeded=true;
                    credit+=14;
                } else {
                    const auto step=count<32 ? 1u : count/16;
                    credit+=7+4*unsigned(count>=32)+2*unsigned(count!=0);
                    for(unsigned vertex=0;vertex<count;vertex+=step) {
                        const auto point=read<BoundPoint>(positions+16*vertex);
                        include_bounds(bounds,point,point);
                        credit+=19;
                    }
                }
                mesh=next;
            }
            section=mesh;
        }
        part=end;
    }
    bounds.center=bounds.lower;
    const auto half=ld32(0xa77b00);
    for(unsigned axis=0;axis<3;++axis)
        bounds.center[axis]=fp::mul(fp::add(bounds.lower[axis],bounds.upper[axis]),half);
    return bounds;
}

inline void finish_model_bounds(Cpu &c) {
    const auto frame=c.r[29].w[0];
    const auto model=ld32(frame+36);
    int credit=0;
    const auto bounds=decode_model_bounds(physical(c.r[2].w[0]),credit);
    at1_model_collection::prepare_bounds(model,bounds);
    st32(model+288,0);
    c.budget-=credit;
    c.r[31].d[0]=ld64(frame+136);
    set32(c.r[29],frame+144);
    c.pc=c.r[31].w[0];
}

inline void expand_billboard_bounds(Cpu &c) {
    const auto address=c.r[4].w[0];
    auto bounds=at1_model_collection::bounds_at(address);
    std::uint32_t radius=0;
    for(unsigned axis=0;axis<3;++axis) {
        for(const auto side:{bounds.lower[axis],bounds.upper[axis]}) {
            const auto extent=fp::ee::sub(c.fcr31,side,bounds.center[axis])&fp::kAbs;
            fpu_compare(c,fp::key(radius)<fp::key(extent));
            if(c.fcr31&kFpuCondition)radius=extent;
        }
    }
    for(unsigned axis=0;axis<3;++axis) {
        bounds.lower[axis]=fp::ee::sub(c.fcr31,bounds.center[axis],radius);
        bounds.upper[axis]=fp::ee::add(c.fcr31,radius,bounds.center[axis]);
    }
    bounds.lower[3]=bounds.upper[3]=ld32(0xa77b3c);
    at1_model_collection::prepare_bounds(address,bounds);
    at1_model_collection::face_camera(address,c.r[5].sw[0]);
    c.budget-=160;
    c.pc=c.r[31].w[0];
}

inline void store_bounds(unsigned stack,const Bounds &bounds) {
    st128(stack,std::bit_cast<Reg128>(bounds.lower));
    st128(stack+16,std::bit_cast<Reg128>(bounds.upper));
}

inline void field_camera_bounds(Cpu &c) {
    using namespace at1_model_collection;
    const auto first=c.r[5].w[0];
    const auto count=unsigned(std::max<std::int64_t>(0,c.r[6].sd[0]));
    const auto backdrop=[&](unsigned ordinal) {
        const auto *model=registry.find(first+model_stride*ordinal);
        return model && model->type==DrawClass::background;
    };
    unsigned ordinal=0;
    int credit=5+2*unsigned(count!=0);
    while(ordinal<count && backdrop(ordinal))++ordinal;
    credit+=9*ordinal;
    Bounds bounds;
    if(ordinal<count) {
        bounds=bounds_at(first+model_stride*ordinal);
        credit+=25;
        for(;ordinal<count;++ordinal) {
            credit+=8;
            if(backdrop(ordinal))continue;
            const auto &current=bounds_at(first+model_stride*ordinal);
            include_bounds(bounds,current.lower,current.upper);
            credit+=15;
        }
        ++credit;
    } else credit+=3;
    const auto stack=c.r[29].w[0]-80;
    set32(c.r[29],stack);
    st64(stack+64,c.r[16].d[0]);
    st64(stack+72,c.r[31].d[0]);
    store_bounds(stack+32,bounds);
    c.f[5]=bounds.lower[0];
    c.budget-=credit;
}

inline void field_fog_bounds(Cpu &c) {
    const auto state=c.r[4].w[0], first=state+1040;
    const auto room=ld32(state+62040);
    const auto count=authored_count(state+62444+4*room);
    Bounds bounds;
    if(count) {
        bounds=at1_model_collection::bounds_at(first);
        for(unsigned ordinal=0;ordinal<count;++ordinal) {
            const auto &current=at1_model_collection::bounds_at(first+at1_model_collection::model_stride*ordinal);
            include_bounds(bounds,current.lower,current.upper);
        }
    }
    const auto stack=c.r[29].w[0]-64;
    set32(c.r[29],stack);
    st64(stack+32,c.r[16].d[0]);
    st64(stack+40,c.r[17].d[0]);
    st64(stack+48,c.r[18].d[0]);
    st64(stack+56,c.r[31].d[0]);
    c.r[18].d[0]=c.r[4].d[0];
    store_bounds(stack,bounds);
    c.budget-=23+unsigned(count!=0)*12+17*count;
}

// The first coefficient in an eligible Shape section is shared game state.
// AUV authors publish its two rates, while the applied scroll phase lives
// here from the first animated model draw through the allocation's lifetime.
struct ScrollChannel {
    std::shared_ptr<const at1_geometry::WorldResources::InputRevision> source;
    UvWord offset{};
};
inline std::map<unsigned,ScrollChannel> scroll_channels;

inline ScrollChannel *scroll_channel(unsigned address) {
    const auto found=scroll_channels.find(address);
    if(found==scroll_channels.end())return nullptr;
    if(found->second.source->value)return &found->second;
    scroll_channels.erase(found);
    return nullptr;
}
inline ScrollChannel &bind_scroll_channel(unsigned address) {
    if(auto *channel=scroll_channel(address))return *channel;
    auto revision=at1_geometry::world_resources.watch_input<ScrollChannel>(address,16);
    if(!revision)throw std::runtime_error("HiP scroll coefficient is outside its resource");
    const auto value=read<UvWord>(address);
    return scroll_channels.emplace(address,ScrollChannel{std::move(revision),value}).first->second;
}
inline scene_source::Vector coefficient_value(unsigned address) {
    if(const auto *channel=scroll_channel(address)) {
        const auto tail=read<UvWord>(advance(address,8));
        return std::bit_cast<scene_source::Vector>(std::array{channel->offset[0],channel->offset[1],tail[0],tail[1]});
    }
    return read<scene_source::Vector>(address);
}
inline void seed_shape_coefficients(unsigned address,const Reg128 &seed) {
    address=physical(address);
    if(auto *channel=scroll_channel(address)) {
        channel->offset={seed.w[0],seed.w[1]};
        st64(address+8,seed.d[1]);
    } else st128(address,seed);
}

struct ScrollLayout {
    mutable std::shared_ptr<const at1_geometry::WorldResources::InputRevision> shape;
    mutable std::vector<unsigned> channels;
};
inline std::shared_ptr<const ScrollLayout> model_scroll_layout(unsigned file) {
    auto &resources=at1_geometry::world_resources;
    auto layout=resources.get_attachment<ScrollLayout>(file,0).first;
    if(!layout) {
        const auto count=read<std::uint32_t>(file+12);
        const auto bytes=advance(file,16ull+16ull*count)-file;
        if(!resources.watch_input<ScrollLayout>(file,bytes))
            throw std::runtime_error("HiP scroll directory is unavailable");
        layout=resources.get_attachment<ScrollLayout>(file,0).first;
    }
    if(layout->shape && layout->shape->value)return layout;
    std::erase_if(scroll_channels,[](const auto &entry){return !entry.second.source->value;});
    const auto shape=shape_source_address(file);
    auto part=advance(shape,16);
    std::vector<unsigned> channels;
    for(unsigned p=0,count=read<std::uint32_t>(shape+12);p<count;++p) {
        const auto end=next_record(part);
        auto section=advance(part,16);
        for(unsigned i=0,n=read<std::uint32_t>(part+12);i<n;++i) {
            if(section>=end || end-section<48)
                throw std::runtime_error("HiP scroll section exceeds the part");
            if(read<std::uint32_t>(section+28)) {
                const auto address=advance(section,16ull*(3ull+(read<std::uint16_t>(section+32)&0x7fffu)));
                if(address>end || end-address<16)
                    throw std::runtime_error("HiP scroll coefficient exceeds the section");
                channels.push_back(address);
            }
            section=next_section(section);
        }
        part=end;
    }
    layout->shape=resources.watch_input<ScrollLayout>(shape,part-shape);
    if(!layout->shape)throw std::runtime_error("HiP scroll source is unavailable");
    layout->channels=std::move(channels);
    return layout;
}
inline void bind_model_common(unsigned model,unsigned common) {
    auto &entry=at1_model_collection::registry.bind_common(model,common);
    entry.camera={read<scene_source::Matrix>(common),read<scene_source::Matrix>(common+64)};
    auto &appearance=entry.appearance;
    appearance.eye=read<at1_model_collection::MaterialVector>(common+192);
    appearance.clip=read<at1_model_collection::MaterialVector>(common+224);
    // The Common allocation already contains its other authored values.
    appearance.color={read<std::uint32_t>(common+240),0x3d4ccccdu,fp::kOne,fp::kOne};
}

inline void model_uv_rate(unsigned model,unsigned axis,std::uint32_t rate) {
    auto *entry=at1_model_collection::registry.find(model);
    if(!entry)throw std::runtime_error("HiP texture motion has no model owner");
    entry->appearance.rate[axis]=rate;
}

inline void model_color(unsigned model,unsigned source,std::uint32_t scale) {
    auto *entry=at1_model_collection::registry.find(model);
    if(!entry)throw std::runtime_error("HiP coloration has no model owner");
    const auto color=read<at1_model_collection::MaterialVector>(source);
    for(unsigned lane=0;lane<color.size();++lane)
        entry->appearance.tint[lane]=fp::mul(color[lane],scale);
}

inline void model_fade_rgb(unsigned model,std::uint32_t amount) {
    if(auto *entry=at1_model_collection::registry.find(model))
        std::fill_n(entry->appearance.tint.begin(),3,amount);
}

inline void model_fade_alpha(unsigned model,std::uint32_t amount) {
    if(auto *entry=at1_model_collection::registry.find(model))entry->appearance.tint[3]=amount;
}

inline unsigned advance_model_appearance(Cpu &c,unsigned address) {
    auto *model=at1_model_collection::registry.find(address);
    if(!model || !model->common)throw std::runtime_error("HiP draw has no model appearance owner");
    auto &appearance=model->appearance;
    appearance.eye=read<at1_model_collection::MaterialVector>(0xc26a00);
    appearance.eye[3]=0;
    appearance.clip=read<at1_model_collection::MaterialVector>(0xc26a40);
    // Keep source-time credits at the next live AUV/draw boundary.
    c.budget-=25+(model->program!=7 ? 2 : 0);
    if(model->program==7 || model->program==10) {
        std::copy(appearance.phase.begin(),appearance.phase.end(),appearance.eye.begin());
        c.budget-=21+15+1;
        for(unsigned axis=0;axis<appearance.phase.size();++axis) {
            auto &phase=appearance.phase[axis];
            phase=fp::ee::add(c.fcr31,phase,appearance.rate[axis]);
            // A signed integral period yields |rate| <= 1. The source
            // truncates each add, so a phase in [0,1) needs at most one wrap.
            if(fp::key(phase)>=fp::key(fp::kOne)) {
                phase=fp::ee::sub(c.fcr31,phase,fp::kOne);
                c.budget-=6+axis;
            }
            const auto negative=fp::key(phase)<fp::key(0u);
            fpu_compare(c,negative);
            if(negative) {
                phase=fp::ee::add(c.fcr31,phase,fp::kOne);
                fpu_compare(c,false);
                c.budget-=8;
            }
        }
    }
    c.budget-=4;
    if(model->program==9 || model->program==10) {
        appearance.color=appearance.tint;
        c.budget-=6;
    }
    return model->program;
}

inline void advance_model_uv(Cpu &c) {
    const auto model=physical(c.r[4].w[0]), common=pointer(model+20);
    const auto layout=model_scroll_layout(pointer(model+76));
    auto *appearance=at1_model_collection::registry.appearance_for(common);
    constexpr std::uint32_t period=0x3f800000u;
    unsigned destination=common+192;
    for(const auto address:layout->channels) {
        auto &channel=bind_scroll_channel(address);
        const auto rates=read<UvWord>(address+8);
        for(unsigned axis=0;axis<2;++axis) {
            auto &offset=channel.offset[axis];
            offset=fp::ee::add(c.fcr31,offset,rates[axis]);
            while(fp::key(offset)>=fp::key(period))
                offset=fp::ee::sub(c.fcr31,offset,period);
            while(fp::key(offset)<fp::key(0u))
                offset=fp::ee::add(c.fcr31,offset,period);
            // Coefficients can override other Common parameters, in section order.
            if(appearance && destination==common+192)appearance->eye[axis]=offset;
            else if(appearance && destination==common+224)appearance->clip[axis]=offset;
            else if(appearance && destination==common+240)appearance->color[axis]=offset;
            else if(ld32(destination+4*axis)!=offset)st32(destination+4*axis,offset);
        }
        destination+=16;
    }
    c.pc=c.r[31].w[0];
}
inline void scroll_state(state::Stream &stream) {
    stream.tag("hipscroll");
    struct Record { unsigned address; UvWord offset; };
    std::vector<Record> records;
    if(stream.saving())for(const auto &[address,channel]:scroll_channels)
        if(channel.source->value)records.push_back({address,channel.offset});
    stream.vec(records,[&](Record &record) {
        stream.pod(record.address);
        stream.pod(record.offset);
    });
    if(stream.loading()) {
        scroll_channels.clear();
        for(const auto &record:records)bind_scroll_channel(record.address).offset=record.offset;
    }
}

inline OrderedShape &admit_ordered_shape(unsigned object) {
    const auto shape=shape_source_address(pointer(object+76));
    if(ordered_shapes.contains(shape) || ordered_models.contains(object))
        throw std::runtime_error("HiP ordered Shape already has a model owner");
    OrderedShape decoded;
    decoded.object=object;
    decoded.lifetime=at1_geometry::world_resources.next_revision();
    const auto count=read<std::uint32_t>(shape+12);
    auto part=advance(shape,16);
    for(unsigned p=0;p<count;++p) {
        auto &ordered=decoded.parts.emplace_back();
        const auto end=next_record(part);
        auto section=advance(part,16);
        for(unsigned s=0,n=read<std::uint32_t>(part+12);s<n;++s) {
            auto &out=ordered.sections.emplace_back();
            out.address=section;
            out.descriptor=first_mesh(section);
            out.ordered_appearance=read<std::uint32_t>(section+12)!=0;
            const auto meshes=read<std::uint32_t>(section+4);
            auto descriptor=out.descriptor;
            bool validated=true;
            for(unsigned m=0;m<meshes;++m) {
                if(descriptor>=end || end-descriptor<16)
                    throw std::runtime_error("HiP ordered descriptor escapes its part");
                const auto next=next_record(descriptor);
                if(next>end)throw std::runtime_error("HiP ordered vertices escape their part");
                const auto first=VertexIndex(out.vertices.size());
                const auto flags=append_vertices(out.vertices,validated,descriptor,shape,part,section);
                if(m==0)out.flags=(flags&~7u)|unsigned(scene_source::WorldTopology::triangles);
                const auto count=out.vertices.size()-first;
                if(scene_source::WorldTopology(flags&7u)==scene_source::WorldTopology::triangles) {
                    for(unsigned i=0;i<count;++i)out.authored_order.push_back(first+i);
                    for(unsigned i=2;i<count;i+=3)out.triangles.push_back({first+i-2,first+i-1,first+i});
                } else {
                    for(unsigned i=2;i<count;++i) {
                        Triangle triangle{first+i-2,first+i-1,first+i};
                        out.authored_order.insert(out.authored_order.end(),triangle.begin(),triangle.end());
                        if(i&1u)std::swap(triangle[0],triangle[1]);
                        out.triangles.push_back(triangle);
                    }
                }
                descriptor=next;
            }
            out.freeze_vertices(validated);
            section=descriptor;
        }
        part=end;
    }
    const auto model=ordered_models.emplace(object,shape).first;
    try {
        return ordered_shapes.emplace(shape,std::move(decoded)).first->second;
    } catch(...) {
        ordered_models.erase(model);
        throw;
    }
}

inline void admit_model_order(Cpu &c) {
    const auto object=physical(c.r[4].w[0]);
    if(!read<std::uint32_t>(object+96)) {
        (void)admit_ordered_shape(object);
        st32(object+96,1);
    }
    c.budget-=26;
    c.pc=c.r[31].w[0];
}
inline void retire_model_order(Cpu &c) {
    const auto object=physical(c.r[4].w[0]);
    if(const auto found=ordered_models.find(object);found!=ordered_models.end()) {
        ordered_shapes.erase(found->second);
        ordered_models.erase(found);
        st32(object+96,0);
    }
    c.budget-=15;
    c.pc=c.r[31].w[0];
}
inline void update_model_order(unsigned object,const Bounds &bounds,const DepthRow &row) {
    object=physical(object);
    auto &shape=ordered_shapes.at(ordered_models.at(object));
    shape.update(bounds,row);
}

inline void ordered_shape_state(state::Stream &stream) {
    stream.tag("hiporder");
    const auto count=stream.count(ordered_shapes.size());
    if(stream.saving()) {
        for(auto &[address,shape]:ordered_shapes) {
            (void)address;
            bool present=shape.bounds.has_value();
            stream.fields(shape.object,present);
            if(present)stream.pod(*shape.bounds);
        }
        return;
    }
    ordered_shapes.clear();ordered_models.clear();
    for(unsigned i=0;i<count;++i) {
        unsigned object{};
        bool present{};
        stream.fields(object,present);
        if(!read<std::uint32_t>(object+96))
            throw std::runtime_error("HiP checkpoint ordered model is inactive");
        auto &shape=admit_ordered_shape(object);
        if(present)stream.pod(shape.bounds.emplace());
    }
}
// Compile only the source program and input bank actually selected by a
// Shape. Plans name offsets and producers; all data comes from the current
// Part. Partial compilation is never published if an allocation fails.
inline const UvPlan &Part::uv_plan(UvMode mode,bool bank) const {
    auto &cached=layout->plans[unsigned(mode)][bank];
    if(cached)return *cached;
    UvPlan plan;
    plan.captures.assign(meshes.size(),UvPlan::no_capture);
    std::array<UvProducer,uv_slots> value;
    for(unsigned i=0;i<value.size();++i)value[i]={UvSource::incoming,0,i};
    const bool animated=mode==UvMode::animated;
    if(animated)plan.samples.resize(meshes.size());
    std::vector<unsigned> phase_start(plan.samples.size());
    std::vector<bool> live_phase(phase_start.size());
    const auto assign=[&](unsigned at,unsigned count,UvProducer producer) {
        for(unsigned i=0;i<count;++i) {
            value[(at+i)&uv_slot_mask]=producer;
            ++producer.first;
        }
    };
    bool side=bank;
    unsigned input=0,phase=0;
    for(unsigned s=0;s<sections.size();++s) {
        const auto &section=sections[s];
        assign(24,section.coefficient_count,{UvSource::section_coefficient,s,0});
        for(auto i=section.begin;i<section.end;++i) {
            const auto &mesh=meshes[i];
            if(mesh.input_words) {
                input=uv_input_base(side);
                side=!side;
                phase=unsigned(i);
                assign(input,mesh.input_words,{UvSource::authored_input,unsigned(i),0});
                if(animated)plan.samples[i]=value[uv_sample_address(mesh.buffer)];
            }
            if(!mesh.source_geometry)continue;
            if(animated) {
                phase_start[i]=phase;
                if(mesh.geometry)live_phase[phase]=true;
            }
            const auto output=input+capacity+mesh.output_offset;
            assign(output,4,{UvSource::output_header,unsigned(i),0});
            assign(output+4,3*mesh.source_geometry->count,{UvSource::vertex,unsigned(i),0});
            const bool anchor=mode==UvMode::anchor && mesh.kind>=5;
            if(anchor)assign(119,1,{UvSource::anchor,unsigned(i),0});
            if(mode==UvMode::anchor || mode==UvMode::marker)
                assign(118,1,{UvSource::marker,unsigned(i),0});
        }
    }
    const auto require_producer=[&](const UvProducer &producer) {
        if(producer.kind!=UvSource::vertex && producer.kind!=UvSource::anchor)return;
        auto &capture=plan.captures[producer.index];
        if(capture==UvPlan::no_capture)capture=plan.capture_count++;
        if(animated)live_phase[phase_start[producer.index]]=true;
    };
    for(unsigned at=0;at<value.size();) {
        const auto first=at++;
        const auto ref=value[first];
        if(ref.kind==UvSource::incoming)continue;
        while(at<value.size() && value[at].kind==ref.kind && value[at].index==ref.index &&
                value[at].first==ref.first+at-first)++at;
        plan.transfers.push_back({first,at-first,ref});
        require_producer(ref);
    }
    for(auto i=phase_start.size();i>0;) {
        auto &sample=plan.samples[--i];
        if(!sample)continue;
        if(live_phase[i])require_producer(*sample);
        else sample.reset();
    }
    plan.runs.resize(meshes.size(),1);
    plan.sections.reserve(sections.size());
    for(const auto &section:sections) {
        UvPlan::SectionPlan range{unsigned(plan.capture_rows.size())};
        for(auto i=section.begin;i<section.end;++i) {
            const bool capture=plan.captures[i]!=UvPlan::no_capture;
            if(capture)plan.capture_rows.push_back(unsigned(i));
            if(capture || meshes[i].geometry)range.uses_program=true;
        }
        range.past_capture=unsigned(plan.capture_rows.size());
        plan.sections.push_back(range);
        // Keep the first row of each phase, material and UV observation.
        // Every following geometry row in a run has the same program.
        for(auto i=section.end;i>section.begin+1;) {
            --i;
            if(i%model_batch_limit && meshes[i].geometry && meshes[i-1].geometry &&
                plan.captures[i]==UvPlan::no_capture && !(animated && meshes[i].input_words))
                plan.runs[i-1]+=plan.runs[i];
        }
    }
    plan.reverse_side=side!=bank;
    return cached.emplace(std::move(plan));
}
inline unsigned render_attributes() {
    return graphics_boot_source::model_attributes();
}
inline PartMaterials &part_materials(const Part &part,unsigned state) {
    auto &materials=part.layout->materials;
    const auto found=std::find_if(materials.begin(),materials.end(),
        [state](const auto &bindings) { return bindings.state==state && bindings.shape_input->value; });
    if (found!=materials.end()) return *found;

    std::erase_if(materials,[](const auto &bindings) { return !bindings.shape_input->value; });
    auto shape_input=at1_geometry::world_resources.watch_input<MaterialInputs>(state+4,8);
    if (!shape_input) throw std::runtime_error("HiP Shape material selectors are unavailable");
    PartMaterials bindings{state,std::move(shape_input),std::vector<SectionMaterial>(part.sections.size())};
    return materials.emplace_back(std::move(bindings));
}
inline std::pair<unsigned,unsigned> section_coefficients(unsigned section,unsigned end) {
    if(section>=end || end-section<48)throw std::runtime_error("HiP coefficient header exceeds its part");
    const auto count=read<std::uint32_t>(section+28);
    if(!count)return {};
    if(count>4)throw std::runtime_error("HiP section coefficients exceed source Common slots");
    const auto address=advance(section,16ull*(3ull+(read<std::uint16_t>(section+32)&0x7fffu)));
    if(address>end || end-address<16u*count)throw std::runtime_error("HiP coefficients exceed their part");
    return {address,count};
}
// Original 337710 primitive grouping and strip/fan carry vertices. This is
// evaluated once from the resource. It is not a frame-time packet builder:
// the resulting local meshes, normal-prefix coefficients and UV phase are
// permanent source data shared by every camera sample and presentation.
inline std::shared_ptr<const Part> prepare_part(unsigned state,unsigned index) {
    const auto capacity=read<std::uint32_t>(state+16);
    if(capacity<18 || capacity>1024)throw std::runtime_error("HiP authored part capacity is invalid");
    const auto attributes=render_attributes()&24u;
    const auto context=std::uint64_t(capacity)|(std::uint64_t(attributes)<<32);
    const auto table=pointer(state+56),slot=advance(table,4ull*index);
    const auto part=pointer(slot);
    const auto shape_address=pointer(state);
    auto shape=ordered_shapes.find(shape_address);
    auto *ordered=shape!=ordered_shapes.end() ? &shape->second.resolve_part(index) : nullptr;
    auto *prepared=ordered ? &ordered->prepared[context] : nullptr;
    if(prepared) {
        if(prepared->part && prepared->revision==ordered->revision)return prepared->part;
    } else if(const auto known=at1_geometry::world_resources.find_object<Part>(part,context))return known;
    if(part!=block(shape_address,index))
        throw std::runtime_error("HiP part has no native source ownership");
    const auto bytes=next_record(part)-part;
    const auto build=[=](Part &out,const std::shared_ptr<const Part> &previous,const auto &unchanged,
                         std::vector<std::pair<std::uint32_t,unsigned>> &ranges) {
            out.lifetime=ordered ? shape->second.lifetime : at1_geometry::world_resources.lifetime(part);
            const auto owns=[&](unsigned at,std::uint64_t size) {
                if(at<part || at-part>bytes || size>bytes-(at-part))
                    throw std::runtime_error("HiP geometry escapes its part source");
            };
            bool same_prefix=previous && previous->normal_plan;
            // Each prepared entry belongs to a frozen part and a single
            // capacity. Skip the entire plan when sorting cannot change weights.
            const bool stable=ordered && same_prefix && std::ranges::all_of(ordered->sections,[](const auto &s) {
                return s.stable_weights();
            });
            auto prefixes=stable ? nullptr : std::make_shared<scene_source::WorldNormalPrefixPlan>();
            std::size_t next_prefix=0;
            std::array<scene_source::WorldGeometry::GuardRef,2> guard_previous{};
            unsigned guard_count=0;
            if(!ordered) {
                ranges.emplace_back(part+4,4);
                ranges.emplace_back(part+12,4);
            }
            unsigned buffer=0,output_offset=0;
            std::size_t input_start=0;
            auto section=advance(part,16);
            const auto group_count=ordered ? ordered->sections.size() : read<std::uint32_t>(part+12);
            if(group_count>bytes/48)throw std::runtime_error("HiP sections exceed their part");
            out.sections.reserve(group_count);
            out.meshes.reserve(previous ? previous->meshes.size() : group_count);
            for(unsigned group=0;group<group_count;++group) {
                const auto *ordered_section=ordered ? &ordered->sections[group] : nullptr;
                if(ordered_section)section=ordered_section->address;
                owns(section,48);
                const auto section_geometry=ordered_section ? ordered_section->descriptor : first_mesh(section);
                owns(section,section_geometry-section);
                const auto [coefficients,coefficient_count]=section_coefficients(section,part+bytes);
                if(ordered && previous && out.layout==previous->layout &&
                   previous->sections[group].coefficient_count!=coefficient_count)
                    out.layout=std::make_shared<Part::Layout>();
                // Coefficient values and texture selectors are instance
                // material data. Their animation must not prepare unchanged
                // local geometry again. Only layout/vertex source writes
                // invalidate the prepared part.
                if(!ordered_section) {
                    ranges.emplace_back(section+4,4);
                    ranges.emplace_back(section+28,4);
                    ranges.emplace_back(section+32,2);
                }
                const auto first_section_mesh=out.meshes.size();
                unsigned input=capacity,output=250;
                auto descriptor=section_geometry;
                const auto meshes=ordered_section ? unsigned(ordered_section->logical_count()!=0) : read<std::uint32_t>(section+4);
                for(unsigned m=0;m<meshes;++m) {
                    std::shared_ptr<const scene_source::WorldGeometry> authored;
                    if(!ordered_section) {
                        owns(descriptor,16);
                        owns(descriptor,16ull+64ull*read<std::uint32_t>(descriptor+12));
                        if(previous) {
                            const auto found=std::lower_bound(previous->authored.begin(),previous->authored.end(),descriptor,
                                [](const auto &entry,unsigned address){return entry.first<address;});
                            if(found!=previous->authored.end() && found->first==descriptor &&
                               unchanged(descriptor+4-part,12+64*found->second->count))authored=found->second;
                        }
                        if(!authored)authored=geometry(descriptor,shape_address,part,section);
                        out.authored.emplace_back(descriptor,authored);
                        ranges.emplace_back(descriptor+4,12+64*authored->count);
                    }
                    const auto logical_count=ordered_section ? unsigned(ordered_section->logical_count()) : authored->count;
                    const auto flags=ordered_section ? ordered_section->flags : read<std::uint32_t>(descriptor+8);
                    const auto kind=flags&7u;
                    constexpr unsigned grouping[]={4,4,3,3,4,4,1};
                    constexpr unsigned overlap[]={0,0,1,0,2,1,0};
                    if(kind>6)throw std::runtime_error("HiP authored primitive is invalid");
                    unsigned cursor=0,remaining=logical_count,batch=0;
                    while(remaining) {
                        if(input<2 || output<3)throw std::runtime_error("HiP source group exceeds its authored capacity");
                        const auto available=std::min((input-2)/4,(output-3)/4);
                        const bool carry_center=kind==5 && cursor!=0;
                        const auto count=std::min(available-available%grouping[kind],remaining+unsigned(carry_center));
                        if(!count || count<=unsigned(carry_center))throw std::runtime_error("HiP source group has no vertices");
                        const bool flushed=available-count<5 || m+1==meshes;
                        using VertexView=scene_source::WorldGeometry::VertexView;
                        const auto view=ordered_section ? ordered_section->vertex_window(cursor,count,carry_center) :
                            std::make_shared<const VertexView>(
                                std::shared_ptr<const VertexView::Table>(authored,&authored->vertices),
                                authored->source_vertices_valid,cursor,count,carry_center);
                        auto local=std::make_shared<scene_source::WorldGeometry>(view);
                        local->variant=context;
                        local->topology=scene_source::WorldTopology(kind);local->count=count;
                        local->guard_sources=guard_previous;local->guard_count=guard_count;
                        // The next group only observes the last two source
                        // positions, not every intermediate copied vertex.
                        guard_previous[1]=count>1 ? scene_source::WorldGeometry::GuardRef{view,count-2} : guard_previous[0];
                        guard_previous[0]={view,count-1};
                        guard_count=std::min(2u,guard_count+count);
                        const auto prefix_group=next_prefix++;
                        if(prefixes) {
                            prefixes->append_view(ordered_section ? ordered_section->weight_window(view,cursor,count,carry_center) : view);
                            // An upstream weight change invalidates every subsequent prefix.
                            same_prefix=same_prefix && prefixes->same_group(*previous->normal_plan,prefix_group);
                        }
                        local->normal_plan=same_prefix ? previous->normal_plan : prefixes;
                        local->normal_group=prefix_group;
                        // Incomplete trailing list primitives consume source
                        // weights but have no raster primitive, just as the
                        // original list assembler. Keep that prefix ordering.
                        unsigned raster=count;
                        if(kind==1 || kind==6)raster-=raster%2;
                        else if(kind==3)raster-=raster%3;
                        else if((kind==4 || kind==5) && raster<3)raster=0;
                        else if(kind==2 && raster<2)raster=0;
                        using Lease=std::shared_ptr<const scene_source::WorldGeometry>;
                        const auto ordinal=out.meshes.size();
                        const auto *prior=same_prefix && ordinal<previous->meshes.size() ? &previous->meshes[ordinal] : nullptr;
                        const auto publish=[](auto &next,const Lease *held) -> Lease {
                            if(held && *held && (*held)->topology==next->topology && (*held)->count==next->count &&
                               (*held)->same_guards(*next,false) && (*held)->same_vertices(*next,false))return *held;
                            next->revision=at1_geometry::world_resources.next_revision();
                            if(!scene_source::valid(*next))throw std::runtime_error("HiP resident group is invalid");
                            return std::move(next);
                        };
                        Mesh item;
                        item.address=descriptor;item.kind=kind;
                        item.batch=batch++;item.buffer=buffer;
                        item.attributes=(attributes&8u)|((flags&attributes)&16u);
                        if(raster) {
                            const bool matches=prior && prior->address==descriptor && prior->batch==item.batch;
                            auto draw=raster==count ? std::move(local) :
                                std::make_shared<scene_source::WorldGeometry>(*local);
                            draw->count=raster;
                            item.geometry=publish(draw,matches ? &prior->geometry : nullptr);
                        }
                        if(raster==count)item.source_geometry=item.geometry;
                        else {
                            // Parameter rows include the non-raster tail as a point set.
                            local->topology=scene_source::WorldTopology::points;
                            item.source_geometry=publish(local,prior ? &prior->source_geometry : nullptr);
                        }
                        if(!output_offset)input_start=ordinal;
                        item.output_offset=output_offset;
                        item.count_word=count|(flushed ? 0x8000u : 0u);
                        output_offset+=4+3*count;
                        out.meshes.push_back(std::move(item));
                        out.meshes[input_start].input_words+=2+4*count;
                        input-=2+4*count;output-=3+4*count;
                        auto consumed=count-unsigned(carry_center);
                        if(consumed!=remaining)consumed-=overlap[kind];
                        if(!consumed || consumed>remaining)throw std::runtime_error("HiP source group does not advance");
                        remaining-=consumed;cursor+=consumed;
                        if(flushed){input=capacity;output=250;++buffer;output_offset=0;}
                    }
                    if(!ordered_section)descriptor=next_record(descriptor);
                }
                if(out.meshes.size()==first_section_mesh) {
                    Mesh item;item.address=section;
                    out.meshes.push_back(std::move(item));
                }
                if(!ordered)prepare_repeat_surface(std::span(out.meshes).subspan(first_section_mesh));
                out.sections.push_back({section,coefficients,coefficient_count,first_section_mesh,out.meshes.size()});
                section=descriptor;
            }
            if(same_prefix)out.normal_plan=previous->normal_plan;
            else {prefixes->seal();out.normal_plan=std::move(prefixes);}
            out.capacity=capacity;
            return true;
        };
    std::shared_ptr<const Part> result;
    if(prepared) {
        auto next=std::make_shared<Part>(prepared->part.get());
        // Ordered vertices were captured by admit_ordered_shape. Validating
        // offsets against the declared extent does not observe those RAM bytes.
        std::vector<std::pair<std::uint32_t,unsigned>> ranges;
        build(*next,prepared->part,[](auto,auto){return false;},ranges);
        *prepared={ordered->revision,next};
        result=std::move(next);
    } else {
        result=at1_geometry::world_resources.get_sparse_object<Part>(part,bytes,source,build,context);
    }
    if(!result)throw std::runtime_error("HiP source part failed preparation");
    return result;
}
using ModelStateLease=std::shared_ptr<const scene_source::WorldModelState>;
class ModelRoster {
    using Draw=std::shared_ptr<const scene_source::WorldDraw>;
    struct Group {
        std::shared_ptr<const at1_geometry::WorldBatchLease> lease;
        bool dirty{};
    };
    struct SectionKey {
        ModelStateLease program;
        scene_source::WorldMaterialLease material;
        std::shared_ptr<const scene_source::WorldAnimation> animation;
        bool operator==(const SectionKey &) const=default;
    };
    std::vector<std::optional<SectionKey>> sections_;
    std::vector<Draw> rows_;
    std::vector<Group> groups_;
public:
    explicit ModelRoster(std::size_t rows) : rows_(rows),groups_((rows+model_batch_limit-1)/model_batch_limit) {}
    void changed_pose() {sections_.clear();}
    // The part, clip record, node index and attributes are fixed for the
    // settled pose. Dirty material rows still compare independently below.
    bool unchanged(unsigned i,const ModelStateLease &program,const scene_source::WorldMaterialLease &material,
                   const std::shared_ptr<const scene_source::WorldAnimation> &animation) {
        if(i>=sections_.size())sections_.resize(i+1);
        auto &key=sections_[i];
        if(key && key->program==program && key->material==material && key->animation==animation)return true;
        key.emplace(SectionKey{program,material,animation});
        return false;
    }
    const Draw &row(std::size_t index) const noexcept {return rows_[index];}
    void replace(std::size_t index,Draw draw) noexcept {
        rows_[index]=std::move(draw);
        groups_[index/model_batch_limit].dirty=true;
    }
    template<class Publish>
    void publish(const Part &part,Publish &&submit) {
        for(std::size_t i=0;i<groups_.size();++i) {
            auto &group=groups_[i];
            if(group.dirty) {
                at1_geometry::WorldBatchLease::Draws draws;
                const auto begin=i*model_batch_limit;
                const auto end=std::min(begin+model_batch_limit,rows_.size());
                for(auto row=begin;row<end;++row)if(rows_[row])draws.push_back(rows_[row]);
                group.lease=draws.empty() ? nullptr :
                    std::make_shared<const at1_geometry::WorldBatchLease>(
                        std::move(draws),group.lease.get(),part.draw_block(unsigned(begin)));
                group.dirty=false;
            }
            if(group.lease)submit(group.lease);
        }
    }
};
class ModelInstance {
    struct Pose {
        scene_source::Matrix model,normal,camera;
        std::array<scene_source::Vector,4> appearance;
        unsigned program,attributes;
        scene_source::WorldJointLease joint;
    };
    std::optional<Pose> previous_pose_;
    std::optional<ModelRoster> roster_;
public:
    std::vector<ModelStateLease> sections;
    std::weak_ptr<const Part> part;
    explicit ModelInstance(const std::shared_ptr<const Part> &owner):sections(owner->sections.size()),part(owner) {}
    ModelRoster *settled_roster(std::size_t meshes,const scene_source::Matrix &model,
                                const scene_source::Matrix &normal,const scene_source::Matrix &camera,
                                const std::array<scene_source::Vector,4> &appearance,
                                unsigned program,unsigned attributes,const scene_source::WorldJointLease &joint) {
        const bool quiet=previous_pose_ && previous_pose_->joint==joint && previous_pose_->program==program && previous_pose_->attributes==attributes &&
            !std::memcmp(&previous_pose_->model,&model,sizeof(model)) &&
            !std::memcmp(&previous_pose_->normal,&normal,sizeof(normal)) &&
            !std::memcmp(&previous_pose_->camera,&camera,sizeof(camera)) &&
            !std::memcmp(&previous_pose_->appearance,&appearance,sizeof(appearance));
        if(!quiet) {
            if(roster_)roster_->changed_pose();
            previous_pose_=Pose{model,normal,camera,appearance,program,attributes,joint};
            return nullptr;
        }
        if(!roster_)roster_.emplace(meshes);
        return &*roster_;
    }
};
struct ModelCameraReceipt {
    std::uint64_t owner{};
    std::shared_ptr<const scene_source::Camera> key;
};
// The Clip count alone defines this table's lifetime. A skipped row
// needs no parameters. Visibility, blends and part selection are live.
struct ModelHierarchy {
    mutable ModelCameraReceipt held_camera;
    unsigned first{};
    mutable std::vector<std::optional<ModelInstance>> instances;

    unsigned record(unsigned index) const {return first+hip_pose::clip_stride*index;}
    ModelInstance &instance(unsigned index,const std::shared_ptr<const Part> &part) const {
        auto &slot=instances[index];
        if(!slot || slot->part.lock()!=part)slot.emplace(part);
        return *slot;
    }
    std::int32_t next(unsigned &index,unsigned blends,auto bind) const {
        for(;index<instances.size();++index) {
            const auto row=record(index);
            if(read<std::uint32_t>(row+8)&1u)continue;
            const auto blend=read<std::uint32_t>(blends+4*index);
            if(blend!=~0u)bind(blend);
            const auto selected=read<std::int32_t>(row+12);
            if(selected!=-1)return selected;
        }
        return -1;
    }
};
inline std::shared_ptr<const ModelHierarchy> model_hierarchy(unsigned address) {
    address=source_address(address,16);
    const auto count_at=address+12;
    const auto hierarchy=at1_geometry::world_resources.get_object<ModelHierarchy>(count_at,4,
        [=]{return source(count_at,4);},[=](ModelHierarchy &out,std::span<const std::uint8_t> input) {
            // The original Shape loop compares the Clip count as signed.
            std::int32_t authored_count;
            std::memcpy(&authored_count,input.data(),sizeof(authored_count));
            const auto count=unsigned(std::max(0,authored_count));
            advance(address,hip_pose::block_header+std::uint64_t(hip_pose::clip_stride)*count);
            out.first=address+hip_pose::block_header;
            out.instances.resize(count);
            return true;
        });
    if(!hierarchy)throw std::runtime_error("HiP Clip hierarchy is invalid");
    return hierarchy;
}

inline constexpr std::array<unsigned,12> programs{
    0x3df5a0,0x3dfb20,0x3e0740,0x3e1790,0x3e0ff0,0x3e3240,
    0x3e39c0,0x3e4190,0x3e47c0,0x3e4df0,0x3e55d0,0x3e64b0};
inline unsigned program_index(unsigned address) {
    address=physical(address);
    for(unsigned i=0;i<programs.size();++i)if(programs[i]==address)return i;
    throw std::runtime_error("HiP model uses an unauthenticated source program");
}
struct UvOutput { scene_source::WorldUvExpression vertex; };
class UvLiteralAnimation final : public scene_source::WorldUvAnimation {
public:
    struct Key {scene_source::VisualTime time;UvWord value;};
    std::vector<Key> keys;
    std::array<std::uint32_t,2> sample(std::int64_t time_ns) const override {
        const auto next=std::upper_bound(keys.begin(),keys.end(),time_ns,
            [](auto time,const Key &key){return time<key.time.time_ns;});
        if(next==keys.begin())return keys.front().value;
        const auto &prior=*std::prev(next);
        if(next==keys.end() || time_ns==prior.time.time_ns)return prior.value;
        const auto fraction=double(time_ns-prior.time.time_ns)/double(next->time.time_ns-prior.time.time_ns);
        UvWord value;
        for(unsigned i=0;i<value.size();++i) {
            const auto from=std::bit_cast<float>(prior.value[i]),to=std::bit_cast<float>(next->value[i]);
            value[i]=std::isfinite(from) && std::isfinite(to) ?
                std::bit_cast<std::uint32_t>(std::lerp(from,to,float(fraction))) : prior.value[i];
        }
        return value;
    }
};
// Programs 3 and 4 leave the transformed light basis at VU words 103..105.
// Rendering uses the original light and pose uniforms. Only an overlapping
// UV read or a save observes the numerical result of these stores.
struct LightBasis {
    scene_source::Basis lights{},normals{};
    scene_source::WorldJointLease joint{};
    static scene_source::Vector row(const scene_source::Basis &lights,unsigned lane) {
        return {lights[0][lane],lights[1][lane],lights[2][lane],float(lane==3)};
    }
    static float dot(const scene_source::Vector &light,const scene_source::Vector &normal) {
        volatile float value=light[0]*normal[0];
        for(unsigned i=1;i<4;++i) {
            volatile float product=light[i]*normal[i];
            value=value+product;
        }
        return value;
    }
    struct UvColumn final : scene_source::WorldUvExpression {
        scene_source::Vector stored;
        scene_source::WorldJointLease joint;
        unsigned column;
        std::array<scene_source::Vector,2> rows;
        UvColumn(const LightBasis &basis,unsigned column) : stored(basis.normals[column]),joint(basis.joint),column(column),
            rows{row(basis.lights,0),row(basis.lights,1)} {}
        UvWord literal_words() const override {
            const auto &normal=joint ? joint->matrices().normal[column] : stored;
            return {std::bit_cast<std::uint32_t>(dot(rows[0],normal)),
                    std::bit_cast<std::uint32_t>(dot(rows[1],normal))};
        }
    };
    scene_source::Basis materialize() const {
        scene_source::Basis result;
        for(unsigned column=0;column<3;++column) {
            const auto &normal=joint ? joint->matrices().normal[column] : normals[column];
            for(unsigned lane=0;lane<4;++lane)result[column][lane]=dot(row(lights,lane),normal);
        }
        return result;
    }
};
// Values carried across Shape invocations. Each Part supplies its already
// resolved transfers. Reads within a Part use its producer references.
class UvBoundary {
    struct Range {
        unsigned begin{},end{},offset{};
        std::shared_ptr<const UvWords> input;
        std::shared_ptr<const UvOutput> output;
        bool anchor{},interpolate{};
        std::uint64_t identity{};
        bool light{};
        scene_source::WorldJointLease joint{};
    };
    std::optional<LightBasis> lights_;
    scene_source::Basis restored_lights_{};
    mutable std::array<std::shared_ptr<scene_source::WorldUvValue>,3> light_columns_{};
    std::vector<Range> ranges_;
    std::array<UvWord,uv_slots> inline_words_{};
    struct Literal {
        UvWord words{};
        bool interpolate{};
        std::uint64_t identity{};
        std::shared_ptr<scene_source::WorldUvValue> value;
        std::shared_ptr<const UvLiteralAnimation> animation;
    };
    mutable std::array<Literal,uv_slots> literals_{};
    struct AuthoredLiteral {
        std::weak_ptr<const UvWords> source;
        unsigned index{};
        std::weak_ptr<scene_source::WorldUvValue> value;
    };
    mutable std::map<unsigned,AuthoredLiteral> authored_literals_;
    struct InputWord final : scene_source::WorldUvExpression {
        std::shared_ptr<const UvWords> source;
        unsigned index{};
        InputWord(std::shared_ptr<const UvWords> source,unsigned index):source(std::move(source)),index(index) {}
        UvWord literal_words() const override {return source->at(index);}
    };
    struct JointWord final : scene_source::WorldUvExpression {
        scene_source::WorldJointLease joint;
        unsigned index;
        JointWord(scene_source::WorldJointLease joint,unsigned index):joint(std::move(joint)),index(index) {}
        UvWord literal_words() const override {
            const auto &pose=joint->matrices();
            return uv_word((index<4 ? pose.world[index] : pose.normal[index-4]).data());
        }
    };
    bool initial_zero_{};
    void replace(Range next) {
        // Only the overwritten interval changes ownership. Rebuilding the
        // entire history here allocates and copies every unrelated mesh lease
        // for each parameter write, although their source values never changed.
        const auto first=std::lower_bound(ranges_.begin(),ranges_.end(),next.begin,
            [](const Range &range,unsigned at){return range.end<=at;});
        const auto last=std::lower_bound(first,ranges_.end(),next.end,
            [](const Range &range,unsigned at){return range.begin<at;});
        const auto begin=std::size_t(first-ranges_.begin()),end=std::size_t(last-ranges_.begin());
        const bool left=begin<end && ranges_[begin].begin<next.begin;
        const bool right=begin<end && ranges_[end-1].end>next.end;
        Range tail;
        if(right) {
            tail=ranges_[end-1];
            tail.offset+=next.end-tail.begin;tail.begin=next.end;
        }
        const auto at=begin+unsigned(left);
        const auto added=1u+unsigned(right);
        const auto old_size=ranges_.size(),new_size=old_size-(end-at)+added;
        // Grow before changing any range so an allocation failure leaves the
        // existing history intact. Ordinary replacements reuse this capacity.
        if(new_size>ranges_.capacity())
            ranges_.reserve(std::max(new_size,std::max(std::size_t{8},2*ranges_.capacity())));
        if(left)ranges_[begin].end=next.begin;
        if(new_size>old_size) {
            ranges_.resize(new_size);
            std::move_backward(ranges_.begin()+end,ranges_.begin()+old_size,ranges_.end());
        } else if(new_size<old_size) {
            std::move(ranges_.begin()+end,ranges_.end(),ranges_.begin()+at+added);
            ranges_.resize(new_size);
        }
        ranges_[at]=std::move(next);
        if(right)ranges_[at+1]=std::move(tail);
    }
    void assign(unsigned at,unsigned count,Range value) {
        while(count) {
            const auto begin=at&uv_slot_mask,n=std::min(count,uv_slots-begin);
            value.begin=begin;value.end=begin+n;replace(value);
            at+=n;count-=n;value.offset+=n;
        }
    }
public:
    void reset(bool known_zero) {ranges_.clear();literals_={};authored_literals_.clear();light_columns_={};initial_zero_=known_zero;}
    void bind_joint(const scene_source::WorldJointLease &joint) {
        Range range;range.joint=joint;
        assign(0,8,std::move(range));
    }
    void bind_lights(const scene_source::Basis &lights,const scene_source::Matrix &normal,
                     const scene_source::WorldJointLease &joint={}) {
        LightBasis basis{lights,{normal[0],normal[1],normal[2]},joint};
        Range range;range.light=true;
        assign(103,3,range);
        lights_=basis;
        light_columns_={};
    }
    scene_source::Basis saved_lights() const {return lights_ ? lights_->materialize() : restored_lights_;}
    void light_state(state::Stream &stream) {
        scene_source::Basis values{};
        if(stream.saving())values=saved_lights();
        stream.pod(values);
        if(stream.loading()){lights_.reset();restored_lights_=values;}
    }
    void authored_words(unsigned at,unsigned count,
                        const std::shared_ptr<const UvWords> &values,unsigned first) {
        assign(at,count,{0,0,first,values,{},false});
    }
private:
    void write_words(unsigned at,const void *data,unsigned count) {
        const auto *bytes=static_cast<const std::uint8_t *>(data);
        for(unsigned i=0;i<count;++i)inline_words_[(at+i)&uv_slot_mask]=uv_word(bytes+16*i);
    }
    void write_guest(unsigned at,unsigned address,unsigned count) {
        address=source_address(address,16u*count);
        if(!deferred_ram::pending.load(std::memory_order_relaxed)) {
            write_words(at,ram_access_range(address,16u*count),count);
            return;
        }
        // Each source qword supplies XY only. A capture in ZW is unrelated.
        for(unsigned i=0;i<count;++i)inline_words_[(at+i)&uv_slot_mask]=read<UvWord>(address+16*i);
    }
public:
    void words(unsigned at,const void *data,unsigned count) {
        assign(at,count,{});
        write_words(at,data,count);
    }
    void guest_words(unsigned at,unsigned address,unsigned count) {
        assign(at,count,{});
        write_guest(at,address,count);
    }
    struct CommonWords {
        std::array<UvWord,8> camera;
        UvWord eye, clip, color;
    };
    void common(unsigned address,const CommonWords *model=nullptr) {
        assign(16,52,{});
        if(model) {
            std::copy(model->camera.begin(),model->camera.end(),inline_words_.begin()+16);
            write_guest(24,address+128,4);
            write_guest(29,address+208,1);
            inline_words_[30]=model->clip;
            inline_words_[31]=model->color;
            write_guest(32,address+256,36);
        } else {
            write_guest(16,address,12);
            write_guest(29,address+208,39);
        }
        // The eye parameter interpolates. Other Common words remain discrete.
        const auto eye=model ? model->eye : read<UvWord>(address+192);
        literal(28,eye,true,address+192);
    }
    void words(unsigned at,std::span<const UvWord> values) {
        assign(at,unsigned(values.size()),{});
        for(unsigned i=0;i<values.size();++i)inline_words_[(at+i)&uv_slot_mask]=values[i];
    }
    void literal(unsigned at,UvWord value,bool interpolate=false,std::uint64_t identity=0) {
        assign(at,1,{0,0,0,{},{},false,interpolate,identity});
        inline_words_[at&uv_slot_mask]=value;
    }
    void projected_words(unsigned at,unsigned count,const std::shared_ptr<const UvOutput> &value,
                         unsigned first,bool anchor) {
        assign(at,count,{0,0,first,{},value,anchor});
    }
private:
    const Range *range_at(unsigned at) const {
        const auto it=std::upper_bound(ranges_.begin(),ranges_.end(),at,
            [](unsigned address,const Range &range){return address<range.begin;});
        const auto *range=it==ranges_.begin() ? nullptr : &*std::prev(it);
        return range && at<range->end ? range : nullptr;
    }
    bool literal_at(unsigned at,const Range *range,UvWord &value) const {
        if(!range) {
            if(!initial_zero_)throw std::runtime_error("HiP source UV history was not restored");
            value={};return true;
        }
        const auto index=range->offset+at-range->begin;
        if(range->joint){value=JointWord(range->joint,index).literal_words();return true;}
        if(range->light){value=LightBasis::UvColumn(*lights_,index).literal_words();return true;}
        if(range->input){value=range->input->at(index);return true;}
        if(!range->output){value=inline_words_[at];return true;}
        return false;
    }
    static scene_source::WorldUvExpression vertex_expression(const UvOutput &output,unsigned index,bool anchor) {
        auto expression=output.vertex;
        if(anchor) {
            expression.kind=scene_source::WorldUvExpression::Kind::anchor;
            expression.vertex=0;
        } else {
            constexpr scene_source::WorldUvExpression::Kind kinds[]{
                scene_source::WorldUvExpression::Kind::stq,scene_source::WorldUvExpression::Kind::color,
                scene_source::WorldUvExpression::Kind::position};
            expression.kind=kinds[index%3];
            expression.vertex=index/3;
        }
        return expression;
    }
public:
    static std::shared_ptr<scene_source::WorldUvValue> vertex_result(
            const UvOutput &output,unsigned index,bool anchor,std::uint64_t frame) {
        auto expression=std::make_shared<scene_source::WorldUvExpression>(vertex_expression(output,index,anchor));
        return std::make_shared<scene_source::WorldUvValue>(std::move(expression),frame);
    }
    std::shared_ptr<scene_source::WorldUvValue> literal_value(unsigned at,UvWord words,
            bool interpolate=false,std::uint64_t identity=0) const {
        auto &literal=literals_[at&uv_slot_mask];
        const scene_source::VisualTime time{scene_source::visual_epoch,
            scene_source::source_time_ns(ps2::now(),ps2::kEeClock)};
        if(literal.value && literal.words==words && literal.interpolate==interpolate &&
           literal.identity==identity && (!interpolate || (literal.animation &&
           literal.animation->keys.back().time==time)))return literal.value;
        auto source=std::make_shared<scene_source::WorldUvExpression>();source->literal=words;
        source->interpolate_literal=interpolate;source->resource=identity;
        if(interpolate) {
            auto animation=std::make_shared<UvLiteralAnimation>();
            if(literal.animation && literal.identity==identity && !literal.animation->keys.empty() &&
               literal.animation->keys.back().time.epoch==time.epoch &&
               literal.animation->keys.back().time.time_ns<=time.time_ns)
                animation->keys=literal.animation->keys;
            if(!animation->keys.empty() && animation->keys.back().time==time)animation->keys.pop_back();
            animation->keys.push_back({time,words});
            const auto end=std::lower_bound(animation->keys.begin(),animation->keys.end(),
                time.time_ns-scene_source::visual_history_ns,
                [](const auto &key,auto time){return key.time.time_ns<time;});
            if(end>animation->keys.begin())animation->keys.erase(animation->keys.begin(),std::prev(end));
            source->literal_animation=animation;literal.animation=std::move(animation);
        } else literal.animation.reset();
        auto value=std::make_shared<scene_source::WorldUvValue>(std::move(source));
        literal.words=words;literal.interpolate=interpolate;literal.identity=identity;
        literal.value=value;
        return value;
    }
    std::shared_ptr<scene_source::WorldUvValue> authored_value(unsigned at,
            const std::shared_ptr<const UvWords> &source,unsigned index) const {
        at&=uv_slot_mask;
        if(const auto prior=authored_literals_.find(at);prior!=authored_literals_.end() &&
           prior->second.index==index && prior->second.source.lock()==source)
            if(const auto value=prior->second.value.lock())return value;
        if(source->ready(index))return literal_value(at,source->at(index));
        // Bank8 may read a raw word from an ordered mesh before graphics
        // has sorted it. Carry that immutable word reference, not an EE sort.
        auto value=std::make_shared<scene_source::WorldUvValue>(std::make_shared<InputWord>(source,index));
        authored_literals_.insert_or_assign(at,AuthoredLiteral{source,index,value});
        return value;
    }
    std::shared_ptr<scene_source::WorldUvValue> sample(unsigned at,std::uint64_t frame) const {
        at&=uv_slot_mask;
        const auto *range=range_at(at);
        if(range && range->joint)return std::make_shared<scene_source::WorldUvValue>(
            std::make_shared<JointWord>(range->joint,range->offset+at-range->begin));
        if(range && range->light) {
            const unsigned column=range->offset+at-range->begin;
            auto &value=light_columns_[column];
            if(!value) {
                auto expression=std::make_shared<LightBasis::UvColumn>(*lights_,column);
                value=std::make_shared<scene_source::WorldUvValue>(std::move(expression));
            }
            return value;
        }
        if(range && range->input)return authored_value(at,range->input,range->offset+at-range->begin);
        UvWord words;
        if(!literal_at(at,range,words))return vertex_result(*range->output,
            range->anchor ? 0u : range->offset+at-range->begin-4,range->anchor,frame);
        const bool interpolate=range && range->interpolate;
        return literal_value(at,words,interpolate,interpolate ? range->identity : 0);
    }
    void state(state::Stream &stream) {
        std::array<UvWord,uv_slots> values{};
        if(stream.saving()) {
            for(unsigned i=0;i<values.size();++i) {
                const auto *range=range_at(i);
                if(literal_at(i,range,values[i]))continue;
                const auto expression=vertex_expression(*range->output,
                    range->anchor ? 0u : range->offset+i-range->begin-4,range->anchor);
                values[i]=scene_source::world_uv_endpoint(expression,scene_source::world_uv_words(expression.program->uv));
            }
        }
        stream.pod(values);
        if(stream.loading()) {
            reset(true);words(0,values);
        }
    }
};
// The Micro plugin has one current source binding, just as the original
// graph has one current Common/program. This is small instance state; it
// owns neither decoded vertices nor a second model command stream.
struct Binding {
    std::uint64_t epoch{};
    unsigned common{},program{},blend{};
    std::array<unsigned,4> coefficients{};
    std::array<scene_source::Matrix,4> blend_values{};
    std::array<scene_source::WorldAnimationBinding,4> blend_animation{};
    std::shared_ptr<const scene_source::WorldSkin> skin;
    bool skin_current{},blend_known{},lights_known{};
    bool input_side{};
    std::array<UvWord,2> headers{};
    UvBoundary uv;
};
inline Binding binding;
inline void reset_source(bool known_zero) {
    binding={};binding.epoch=scene_source::world_epoch.load(std::memory_order_acquire);
    ordered_shapes.clear();ordered_models.clear();scroll_channels.clear();
    binding.blend_known=binding.lights_known=known_zero;
    binding.blend_animation={};
    binding.uv.reset(known_zero);
}
inline void source_state(state::Stream &stream) {
    stream.tag("hipscene");
    stream.pod(binding.common);stream.pod(binding.program);stream.pod(binding.blend);
    stream.pod(binding.coefficients);stream.pod(binding.blend_values);
    binding.uv.light_state(stream);stream.pod(binding.blend_known);stream.pod(binding.lights_known);
    stream.pod(binding.input_side);stream.pod(binding.headers);binding.uv.state(stream);
    ordered_shape_state(stream);
    scroll_state(stream);
    hip_pose::joint_state(stream);
    hip_pose::clip_state(stream);
    if(stream.loading()) {
        binding.blend_animation={};
        binding.skin.reset();binding.skin_current=false;
        binding.epoch=scene_source::world_epoch.load(std::memory_order_acquire);
        if(binding.program)(void)program_index(binding.program);
        if(binding.common)source_address(binding.common,832);
    }
}
inline void binding_epoch() {
    if(binding.epoch!=scene_source::world_epoch.load(std::memory_order_acquire))reset_source(false);
}
inline void bind_blend(unsigned address) {
    binding.blend=physical(address);
    binding.blend_values=read<std::array<scene_source::Matrix,4>>(binding.blend);
    for(unsigned i=0;i<binding.blend_animation.size();++i)
        binding.blend_animation[i]=hip_pose::blend_animation(binding.blend+64*i);
    binding.blend_known=true;
    binding.skin_current=false;
    binding.uv.words(72,binding.blend_values.data(),16);
}
inline void bind_lights(const scene_source::Matrix &normal,const scene_source::WorldJointLease &joint={}) {
    const auto program=program_index(binding.program);
    if(program!=3 && program!=4)return;
    binding.uv.bind_lights(read<scene_source::Basis>(binding.common+256),normal,joint);
    binding.lights_known=true;
}
inline void bind_micro(unsigned state,bool publish=true) {
    state=source_address(state,56);
    binding_epoch();
    auto selected=read<std::int32_t>(state+32);
    const auto count=read<std::uint32_t>(state+52);
    if(selected < -1)throw std::runtime_error("HiP program selector is invalid");
    if(selected>=0) {
        if(unsigned(selected)>=count){selected=0;st32(state+32,0);}
        binding.program=pointer(advance(pointer(state+36),4ull*unsigned(selected)));
        (void)program_index(binding.program);
        if(publish) {
            const auto flags=read<std::uint32_t>(advance(pointer(state+40),4ull*unsigned(selected)));
            binding.input_side=false;
            binding.headers={UvWord{1,0x20000000u},UvWord{0,(flags&2u ? 4u : 3u)<<28}};
            binding.uv.literal(8,binding.headers[0]);binding.uv.literal(9,binding.headers[1]);
        }
    }
    binding.common=source_address(pointer(state+44),832);
    for(unsigned i=0;i<4;++i)binding.coefficients[i]=binding.common+128+16*i;
    if(publish) {
        if(const auto *model=at1_model_collection::registry.model_for_common(binding.common)) {
            const auto &appearance=model->appearance;
            UvBoundary::CommonWords words{{},uv_word(appearance.eye.data()),uv_word(appearance.clip.data()),
                uv_word(appearance.color.data())};
            for(unsigned column=0;column<4;++column) {
                words.camera[column]=uv_word(model->camera.combined[column].data());
                words.camera[column+4]=uv_word(model->camera.view[column].data());
            }
            binding.uv.common(binding.common,&words);
        } else binding.uv.common(binding.common);
    }
}
inline void author_part(Cpu &c) {
    const auto state=physical(c.r[4].w[0]),index=c.r[5].w[0];
    const auto part=block(pointer(state),index);
    st32(advance(pointer(state+56),4ull*index),part);
    c.r[2].d[0]=0;c.budget-=8;c.pc=c.r[31].w[0];
}
inline void cached_prepare(Cpu &c) {
    // The guest cache flag is consumed here. Part registration already
    // published the source table; only a selected Shape needs its meshes.
    st32(c.r[4].w[0]+60,0);
    c.r[2].d[0]=0;c.budget-=2;c.pc=c.r[31].w[0];
}
inline void inherit_part(unsigned state,unsigned index) {
    // Recovery needs the last writers of four Common slots. The geometry,
    // materials and depth order of these already-visited parts are unrelated.
    const auto shape=pointer(state),part=block(shape,index),end=next_record(part);
    if(pointer(advance(pointer(state+56),4ull*index))!=part)
        throw std::runtime_error("HiP part has no native source ownership");
    const auto inherit=[&](unsigned section) {
        const auto [address,count]=section_coefficients(section,end);
        for(unsigned i=0;i<count;++i)binding.coefficients[i]=address+16*i;
    };
    if(const auto ordered=ordered_shapes.find(shape);ordered!=ordered_shapes.end()) {
        for(const auto &section:ordered->second.parts.at(index).sections)inherit(section.address);
    } else {
        auto section=advance(part,16);
        const auto count=read<std::uint32_t>(part+12);
        for(unsigned i=0;i<count;++i) {
            inherit(section);
            if(i+1<count)section=next_section(section);
        }
    }
}
inline void inherit_shape(unsigned state) {
    const auto hierarchy=model_hierarchy(pointer(state+12));
    const auto blends=pointer(state+52);
    for(unsigned index=0;;++index) {
        const auto part=hierarchy->next(index,blends,[](unsigned blend){binding.blend=physical(blend);});
        if(part==-1)return;
        inherit_part(state,unsigned(part));
    }
}
inline bool recover_binding(unsigned node,unsigned target,unsigned depth=0) {
    // Only used once after loading a state between graph callbacks. Read the
    // same ordered source graph; never execute callbacks or rebuild packets.
    if(!node)return false;
    if(depth>=128)throw std::runtime_error("HiP source graph exceeds its nesting bound");
    source_address(node,32);
    if(read<std::uint8_t>(node+3)&16u)return false;
    if(node==target)return true;
    const auto callback=pointer(node+8),state=pointer(node+24);
    if(callback==0x3360d0 && state)bind_micro(state,false);
    else if(callback==0x338378 && state && binding.common)inherit_shape(state);
    const auto children=read<std::int8_t>(node+16);
    for(int i=0;i<children;++i) {
        const auto slot=advance(node,32ull+16ull*unsigned(i));
        if(read<std::uint8_t>(slot+3)&16u)continue;
        const auto child=pointer(slot+8);
        constexpr std::uint64_t uid_mask=0x00ffffff00ffff00ull;
        if(child && (read<std::uint64_t>(child)&uid_mask)==(read<std::uint64_t>(slot)&uid_mask))
            if(recover_binding(child,target,depth+1))return true;
    }
    return false;
}
inline void begin_binding(unsigned) {
    binding_epoch();
    if(!binding.common || !binding.program) {
        binding.common=binding.program=binding.blend=0;binding.coefficients={};
        const auto current=pointer(0xa836dc),root=pointer(0xa836d8);
        if(!root || !current || !recover_binding(root,current) || !binding.common || !binding.program)
            throw std::runtime_error("HiP draw has no source Micro binding");
    }
}
inline at1_model_collection::ModelCamera common_camera(unsigned common) {
    if(const auto *model=at1_model_collection::registry.model_for_common(common))return model->camera;
    return {read<scene_source::Matrix>(common),read<scene_source::Matrix>(common+64)};
}
inline scene_source::Camera model_camera(unsigned common,const at1_model_collection::ModelCamera &matrices,
                                         ModelCameraReceipt &held) {
    constexpr unsigned camera=scene_camera::model_context;
    const auto projection=read<scene_source::Matrix>(camera);
    if(matrices.combined==read<scene_source::Matrix>(camera+192) && matrices.view==read<scene_source::Matrix>(camera+64))
        if(const auto *known=field_camera::find_matrices(matrices.view,projection);
           known && (!scene_camera::map_model(*known) || field_camera::map_picture.matches(*known,matrices.combined))) {
            held={};
            return *known;
        }
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    const auto *model=at1_model_collection::registry.model_for_common(common);
    if(model && model->type==at1_model_collection::DrawClass::background)
        if(const auto *known=field_camera::map_model_view(matrices.view,matrices.combined)) {
            held={};
            return *known;
        }
    if(!model || model->facing!=at1_model_collection::CameraFacing::scene) {
        held={};
        if(const auto *value=field_camera::hold_matrices(common,matrices.combined,identity))return *value;
        throw std::runtime_error("Invalid HiP camera matrix");
    }
    // A matrix-only key evicted before an edit is a terminal observation.
    // Reuse that exact detached endpoint instead of displacing the next
    // live owner. Field yaw/zoom cuts address nonzero camera objects,
    // never a matrix-only source. A changed matrix or epoch still cuts.
    const auto &key=held.key;
    if(key && held.owner==model->lifetime && key->identity==(std::uint64_t(common)<<32) &&
       key->time.epoch==scene_source::visual_epoch && field_camera::current_epoch() &&
       (key->generation>>32)==field_camera::producer_epoch &&
       !std::memcmp(&matrices.combined,&key->view,sizeof(key->view)) &&
       std::ranges::none_of(field_camera::cameras,[&](const auto &slot) {
           return slot.context==common && (slot.camera.sample!=key->sample || !slot.camera.generation);
       }))return *key;
    const auto *lease=field_camera::hold_matrices_lease(common,matrices.combined,identity);
    if(!lease)throw std::runtime_error("Invalid HiP camera matrix");
    held={model->lifetime,*lease};
    return *held.key;
}
inline scene_source::WorldModelState model_state(const scene_source::Matrix &normal,
        const std::array<unsigned,4> &coefficients,const std::array<scene_source::Vector,4> &appearance,
        const scene_source::Matrix &view_projection) {
    scene_source::WorldModelState result;
    result.program=program_index(binding.program);
    result.camera=view_projection;
    result.normal=normal;
    result.eye=appearance[0];result.fog=appearance[1];result.clip=appearance[2];result.color=appearance[3];
    result.lights=read<scene_source::Basis>(binding.common+256);
    result.light_color=read<std::array<scene_source::Vector,4>>(binding.common+384);
    for(unsigned i=0;i<4;++i)result.coefficients[i]=coefficient_value(coefficients[i]);
    if(result.program==5) {
        if(!binding.blend_known)throw std::runtime_error("HiP weighted model has no restored blend parameters");
        if(!binding.skin_current) {
            if(!binding.skin || std::memcmp(&binding.skin->matrices,&binding.blend_values,sizeof(binding.blend_values)) ||
               binding.skin->joints!=binding.blend_animation)
                binding.skin=std::make_shared<const scene_source::WorldSkin>(binding.blend_values,binding.blend_animation);
            binding.skin_current=true;
        }
        result.skin=binding.skin;
    }
    return result;
}
// Preserve authored float words, including signed zero and NaN payloads.
inline bool same_model_state(const scene_source::WorldModelState &a,
                             const scene_source::WorldModelState &b) noexcept {
    const auto same=[](const auto &left,const auto &right) {
        return !std::memcmp(&left,&right,sizeof(left));
    };
    return a.program==b.program && a.uv==b.uv && a.joint==b.joint && same(a.camera,b.camera) && same(a.normal,b.normal) &&
        same(a.eye,b.eye) && same(a.fog,b.fog) && same(a.clip,b.clip) && same(a.color,b.color) &&
        same(a.coefficients,b.coefficients) && same(a.lights,b.lights) && same(a.light_color,b.light_color) &&
        (a.skin==b.skin || (a.skin && b.skin && same(a.skin->matrices,b.skin->matrices) && a.skin->joints==b.skin->joints));
}
// Sample live game values at each Shape invocation. Meshes share the
// resulting immutable lease. Reuse an identical section snapshot when the
// program has no UV expression tied to ordered history.
class InstanceParameters {
    const scene_source::Matrix &normal_;
    const scene_source::WorldJointLease &joint_;
    const std::array<scene_source::Vector,4> &appearance_;
    const scene_source::Matrix &view_projection_;
    std::array<unsigned,4> coefficients_;
    unsigned changed_{};
    ModelStateLease current_;
public:
    InstanceParameters(const scene_source::Matrix &normal,const scene_source::WorldJointLease &joint,
                       const std::array<unsigned,4> &coefficients,
                       const std::array<scene_source::Vector,4> &appearance,
                       const scene_source::Matrix &view_projection) noexcept
        : normal_(normal),joint_(joint),appearance_(appearance),view_projection_(view_projection),
          coefficients_(coefficients) {}
    void bind(const Section &section) noexcept {
        // A section replaces a contiguous prefix. Several material-only
        // sections may precede the next actual program demand.
        for(unsigned j=0;j<section.coefficient_count;++j)coefficients_[j]=section.coefficients+16*j;
        changed_=std::max(changed_,section.coefficient_count);
    }
    const auto &coefficients() const noexcept {return coefficients_;}
    const ModelStateLease &get(const std::shared_ptr<scene_source::WorldUvValue> &uv,ModelStateLease *previous=nullptr) {
        if(current_ && !changed_ && current_->uv==uv)return current_;
        auto value=current_ ? *current_ : model_state(normal_,coefficients_,appearance_,view_projection_);
        if(current_)for(unsigned i=0;i<changed_;++i)
            value.coefficients[i]=coefficient_value(coefficients_[i]);
        changed_=0;
        value.uv=uv;value.joint=joint_;
        if(previous && *previous && same_model_state(value,**previous))current_=*previous;
        else {
            current_=std::make_shared<scene_source::WorldModelState>(std::move(value));
            if(previous)*previous=current_;
        }
        return current_;
    }
};
class PartUvEvaluation {
    const Part &part_;
    const UvPlan &plan_;
    unsigned attributes_;
    UvMode mode_;
    std::array<std::shared_ptr<UvOutput>,8> inline_captures_{};
    std::vector<std::shared_ptr<UvOutput>> large_captures_;
    std::span<std::shared_ptr<UvOutput>> captures_;

    std::array<UvWord,4> headers(const Mesh &mesh) const {
        return {binding.headers[0],UvWord{mesh.kind,0},
            UvWord{(attributes_&65535u)|mesh.attributes,0},
            UvWord{mesh.count_word&65535u,binding.headers[1][1]}};
    }
    UvWord marker(const Mesh &mesh) const {
        const bool anchor=mode_==UvMode::anchor && mesh.kind>=5;
        return {0,std::bit_cast<std::uint32_t>(anchor ? 1.f : -1.f)};
    }
    UvWord coefficient(const UvProducer &producer,unsigned offset=0) const {
        const auto address=part_.sections[producer.index].coefficients+16*(producer.first+offset);
        const auto value=coefficient_value(address);
        return uv_word(value.data());
    }
    const std::shared_ptr<UvOutput> &capture(unsigned mesh) const {
        return captures_[plan_.captures[mesh]];
    }
public:
    PartUvEvaluation(const Part &part,UvMode mode,unsigned attributes)
        : part_(part),plan_(part.uv_plan(mode,binding.input_side)),
          attributes_(attributes),mode_(mode),
          large_captures_(plan_.capture_count>inline_captures_.size() ? plan_.capture_count : 0),
          captures_(large_captures_.empty() ? std::span(inline_captures_).first(plan_.capture_count) :
                                            std::span(large_captures_)) {}
    const UvPlan &plan() const {return plan_;}
    bool needs_capture(std::size_t mesh) const {
        return plan_.captures[mesh]!=UvPlan::no_capture;
    }
    bool has_sample(std::size_t mesh) const {return plan_.has_sample(mesh);}
    std::shared_ptr<scene_source::WorldUvValue> sample(std::size_t mesh,std::uint64_t frame) const {
        const auto &ref=*plan_.samples[mesh];
        const auto slot=uv_sample_address(part_.meshes[mesh].buffer);
        switch(ref.kind) {
        case UvSource::incoming:return binding.uv.sample(ref.first,frame);
        case UvSource::section_coefficient:return binding.uv.literal_value(slot,coefficient(ref));
        case UvSource::authored_input:return binding.uv.authored_value(slot,part_.authored_input(ref.index),ref.first);
        case UvSource::output_header:return binding.uv.literal_value(slot,headers(part_.meshes[ref.index])[ref.first]);
        case UvSource::vertex:case UvSource::anchor:
            return UvBoundary::vertex_result(*capture(ref.index),ref.first,ref.kind==UvSource::anchor,frame);
        case UvSource::marker:return binding.uv.literal_value(slot,marker(part_.meshes[ref.index]));
        }
        throw std::runtime_error("HiP UV phase has an unknown producer");
    }
    void retain(std::size_t index,std::uint64_t resource,std::uint64_t instance,
                const scene_source::Matrix &model,const scene_source::Camera &camera,
                const ModelStateLease &program,
                std::shared_ptr<const scene_source::WorldAnimation> animation={},unsigned joint=0) {
        const auto &mesh=part_.meshes[index];
        auto output=std::make_shared<UvOutput>();
        auto &vertex=output->vertex;
        vertex.resource=mesh.source_geometry==mesh.geometry ? resource :
            (std::uint64_t(0xc0000000u|mesh.batch)<<32)|mesh.address;
        vertex.frame=camera.sample;vertex.lifetime=part_.lifetime;vertex.instance=instance;
        vertex.geometry=mesh.source_geometry;vertex.model=model;vertex.program=program;vertex.camera=camera;
        vertex.visual=field_camera::visual_snapshot(camera);vertex.animation=std::move(animation);vertex.animation_joint=joint;
        captures_[plan_.captures[index]]=std::move(output);
    }
    void commit() const {
        for(const auto &[destination,count,ref]:plan_.transfers) {
            switch(ref.kind) {
            case UvSource::section_coefficient: {
                std::array<UvWord,4> values;
                for(unsigned i=0;i<count;++i)values[i]=coefficient(ref,i);
                binding.uv.words(destination,std::span(values).first(count));
                break;
            }
            case UvSource::authored_input:
                binding.uv.authored_words(destination,count,part_.authored_input(ref.index),ref.first);
                break;
            case UvSource::output_header: {
                const auto values=headers(part_.meshes[ref.index]);
                binding.uv.words(destination,std::span(values).subspan(ref.first,count));
                break;
            }
            case UvSource::vertex:case UvSource::anchor:
                binding.uv.projected_words(destination,count,capture(ref.index),ref.first+4,ref.kind==UvSource::anchor);
                break;
            case UvSource::marker:binding.uv.literal(destination,marker(part_.meshes[ref.index]));break;
            case UvSource::incoming:throw std::runtime_error("HiP UV transfer has no producer");
            }
        }
        if(plan_.reverse_side)binding.input_side=!binding.input_side;
    }
};
inline std::array<scene_source::Vector,4> model_appearance(unsigned common) {
    if(const auto *appearance=at1_model_collection::registry.appearance_for(common)) {
        return {std::bit_cast<scene_source::Vector>(appearance->eye),
            read<scene_source::Vector>(common+208),std::bit_cast<scene_source::Vector>(appearance->clip),
            std::bit_cast<scene_source::Vector>(appearance->color)};
    }
    return read<std::array<scene_source::Vector,4>>(common+192);
}

inline void draw(Cpu &c,unsigned state) {
    begin_binding(state);
    const auto clip=pointer(state+12);
    const auto hierarchy=model_hierarchy(clip);
    const auto blends=pointer(state+52);
    unsigned index=0;
    auto selected=hierarchy->next(index,blends,bind_blend);
    if(selected==-1)return;
    const auto submit_group=at1_geometry::world_batch_submit.load(std::memory_order_acquire);
    const auto submit_roster=at1_geometry::world_retained_submit.load(std::memory_order_acquire);
    if(!submit_group)throw std::runtime_error("HiP persistent scene consumer is unavailable");
    const auto matrices=common_camera(binding.common);
    const auto &view_projection=matrices.combined;
    const auto camera=model_camera(binding.common,matrices,hierarchy->held_camera);
    const auto shader_program=program_index(binding.program);
    const auto mode=uv_mode(shader_program);
    const auto appearance=model_appearance(binding.common);
    const auto common_attributes=read<std::uint32_t>(binding.common+216);
    const auto prepare_uv=at1_geometry::world_uv_prepare.load(std::memory_order_acquire);
    const auto transforms=hip_pose::clip_transforms(clip);
    for(;selected!=-1;++index,selected=hierarchy->next(index,blends,bind_blend)) {
        const auto record=hierarchy->record(index);
        // Imported Clip rows already contain matrices. A hierarchy-owned row
        // carries an immutable joint until a draw, Bank8 read or save needs it.
        const auto *stored=transforms->stored_for_shape(index);
        const scene_source::WorldJointLease joint=stored ? nullptr : transforms->shape_joint(index);
        static constexpr hip_pose::JointTransform unused{};
        const auto &transform=stored ? *stored : unused;
        if(joint)binding.uv.bind_joint(joint);
        else binding.uv.words(0,&transform,8);
        binding.uv.guest_words(10,state+16,2);
        bind_lights(transform.normal,joint);
        const auto part=prepare_part(state,unsigned(selected));
        const auto &model=transform.world;
        PartUvEvaluation animation(*part,mode,common_attributes);
        InstanceParameters parameters(transform.normal,joint,binding.coefficients,appearance,view_projection);
        auto *retained=mode==UvMode::animated ? nullptr : &hierarchy->instance(index,part);
        std::shared_ptr<scene_source::WorldUvValue> uv;
        const bool grouped=part->meshes.size()>1;
        // A changing pose batches directly. The shared rows are useful once
        // repeated source invocations attest a stable transform and camera.
        auto *roster=retained && grouped ? retained->settled_roster(part->meshes.size(),model,
            transform.normal,view_projection,appearance,shader_program,common_attributes,joint) : nullptr;
        at1_geometry::WorldModelBatch group{};
        const auto flush_group=[&] {
            if(!group.size())return;
            if(!submit_group(c,0,std::move(group)))throw std::runtime_error("HiP authored scene group submission failed");
            group={};
        };
        // A section only replaces its authored coefficients. Remaining slots
        // still inherit their actual producers from the previous section.
        auto &materials=part_materials(*part,state);
        const scene_source::WorldMaterialLease no_material;
        const ModelStateLease no_program;
        for(std::size_t section_index=0;section_index<part->sections.size();++section_index) {
            const auto &section=part->sections[section_index];
            auto *previous=retained ? &retained->sections[section_index] : nullptr;
            parameters.bind(section);
            const auto &plan=animation.plan();
            const auto &section_material=section.begin<section.end ? materials.get(section_index,section.address) : no_material;
            if(roster) {
                // A settled roster never has a sampled UV expression. Only
                // the transfers which survive to a future Bank8 read are live.
                const auto &range=plan.sections[section_index];
                const auto &state_key=range.uses_program ? parameters.get({},previous) : no_program;
                if(roster->unchanged(unsigned(section_index),state_key,section_material,transforms->animation)) {
                    for(auto n=range.first_capture;n<range.past_capture;++n) {
                        const auto m=plan.capture_rows[n];
                        const auto &mesh=part->meshes[m];
                        animation.retain(m,(std::uint64_t(0x80000000u|mesh.batch)<<32)|mesh.address,
                            (std::uint64_t(record)<<32)|(m+1),model,camera,state_key,transforms->animation,index);
                    }
                    continue;
                }
            }
            for(auto m=section.begin;m<section.end;m+=roster ? 1u : plan.runs[m]) {
                const auto &mesh=part->meshes[m];
                if(mesh.input_words) {
                    uv.reset();
                    if(animation.has_sample(m)) {
                        flush_group();
                        uv=animation.sample(m,camera.sample);
                        if(!prepare_uv || !prepare_uv(c,0,uv))throw std::runtime_error("HiP UV parameter preparation failed");
                    }
                }
                const auto resource=(std::uint64_t(0x80000000u|mesh.batch)<<32)|mesh.address;
                const auto instance=(std::uint64_t(record)<<32)|(m+1);
                const auto &material=m==section.begin ? section_material : no_material;
                const auto primitive=mesh.kind|mesh.attributes|common_attributes;
                const bool capture=animation.needs_capture(m);
                const auto &program=mesh.geometry || capture ? parameters.get(uv,previous) : no_program;
                if(capture)animation.retain(m,resource,instance,model,camera,program,transforms->animation,index);
                if(!mesh.geometry && !material) {
                    if(roster && roster->row(m))roster->replace(m,{});
                    continue;
                }
                // The row's geometry, identity and lifetime come from the
                // same retained Part. Camera sample and frame are delivered
                // separately. An ordered UV write still runs on every visit.
                if(roster) {
                    const auto &prior=roster->row(m);
                    if(prior && prior->material==material && (!mesh.geometry ||
                       (prior->program==program && prior->prim==primitive &&
                        prior->animation==transforms->animation && prior->animation_joint==index &&
                        !std::memcmp(&prior->model,&model,sizeof(model)))))continue;
                }
                if(!roster) {
                    const auto &block=part->draw_block(unsigned(m));
                    if(!group.uses(block)) {
                        flush_group();
                        group={block,record,common_attributes,index,camera,model,transforms->animation};
                    }
                    group.append(unsigned(m),program,material,plan.runs[m]);
                    if(group.size()==model_batch_limit)flush_group();
                    continue;
                }
                scene_source::WorldDraw item;
                item.resource=resource;item.instance=instance;item.lifetime=part->lifetime;
                item.frame=camera.sample;item.material=material;
                if(mesh.geometry) {
                    item.geometry=mesh.geometry;item.space=scene_source::WorldSpace::world;
                    item.model=model;item.animation=transforms->animation;item.animation_joint=index;
                    item.source.version=scene_source::qmap_version;item.source.kind=scene_source::qmap_quad;
                    item.source.camera=camera;item.prim=primitive;
                    item.program=program;
                } else item.material_only=true;
                roster->replace(m,std::make_shared<const scene_source::WorldDraw>(std::move(item)));
            }
        }
        animation.commit();
        if(roster)roster->publish(*part,[&](const auto &lease) {
            if(!submit_roster || !submit_roster(c,0,lease,camera,camera.sample))
                throw std::runtime_error("HiP retained scene roster publication failed");
        });
        else flush_group();
        binding.coefficients=parameters.coefficients();
    }
}

inline void submission(Cpu &c) {
    auto &r=c.r;
    set32(r[29],r[29].w[0]-96);
    for(unsigned reg=16;reg<=20;++reg)st64(r[29].w[0]+16*(reg-16),r[reg].d[0]);
    st64(r[29].w[0]+80,r[31].d[0]);r[17].d[0]=r[4].d[0];
    begin_binding(physical(r[17].w[0]));
    // Capture source image samples at the authored upload frontier. Both
    // publication and the following draws enter the same native work queue;
    // no guest command allocator, DMA cursor or wait is involved.
    hip_textures::flush(c);
    draw(c,physical(r[17].w[0]));
    r[31].d[0]=ld64(r[29].w[0]+80);
    for(unsigned reg=16;reg<=20;++reg)r[reg].d[0]=ld64(r[29].w[0]+16*(reg-16));
    set32(r[29],r[29].w[0]+96);r[2].d[0]=0;c.budget-=16;c.pc=r[31].w[0];
}
} // namespace ps2::hip_scene
#endif
