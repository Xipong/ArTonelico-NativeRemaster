#include "at1/effect_recipe_compiler.hpp"
#include "at1/effect_trig.hpp"
#include "effect_projected_hse_retail.inc"

#include <iostream>

#ifdef AT1_PROJECTED_HSE_VULKAN
#include "effect_mode5_vulkan.hpp"
#endif

namespace {
using namespace ps2;
namespace recipe=at1::effect_recipe;
static auto compile_effect(const recipe::Input &input,recipe::Source source) {
    return recipe::compile(recipe::plan(input),input.author,(input.flags&0x200)!=0,source);
}
namespace model=at1::effect_author;
namespace hse=at1::hse_source;
namespace geom=at1::hse_geometry;
using Matrix=at1::effect_projection::Matrix;
constexpr unsigned actor_address=0x13000,descriptor=0x10000,asset=0x200000,groups=0x10080;
constexpr unsigned context=0xd01850,writer=0xae0000-5696,sink=0x1800000,stack=0x1f00000,returned=0xdeadbeef;

auto trig(void *clocks,float radians) noexcept -> std::optional<geom::SinCos> {
    Cpu c{};
    set32(c.r[29],stack-0x10000);
    c.budget=100000;
    const auto call=[&](unsigned entry) {
        set32(c.r[31],returned);
        c.f[12]=std::bit_cast<std::uint32_t>(radians);
        gen::unit_00B2(c,entry,0);
        assert(c.pc==returned && c.r[29].w[0]==stack-0x10000);
        return std::bit_cast<float>(c.f[0]);
    };
    const geom::SinCos result{call(287),call(278)};
    if(clocks)*static_cast<unsigned *>(clocks)=100000-c.budget;
    return result;
}

struct Resources {
    hse::Pose pose;
    std::shared_ptr<hse::IndexedImage> image=std::make_shared<hse::IndexedImage>();
    Resources() { image->indices.resize(65536); }
    static auto get_pose(void *p,const recipe::Actor &) -> std::shared_ptr<const hse::Pose> {
        return std::make_shared<const hse::Pose>(static_cast<Resources *>(p)->pose);
    }
    static auto get_image(void *p,std::uint16_t) -> recipe::Source::Atlas {
        return {static_cast<Resources *>(p)->image,1};
    }
};

void install(const recipe::Actor &a,const hse::Pose &pose,bool sprites) {
    std::fill(ram.begin()+actor_address,ram.begin()+actor_address+160,0);
    st32(actor_address+8,descriptor);
    st32(descriptor+4,asset+12);
    st32(descriptor+12,asset+24);
    st32(descriptor+16,groups);
    st32(groups,asset+28);
    st16(asset+12,0);
    st16(asset+18,pose.x);
    st16(asset+20,pose.y);
    st8(asset+24,pose.parts.size());
    for (unsigned i=0;i<32;++i) st16(actor_address+52+2*i,a.image_slots[i]);
    st16(actor_address+12,a.x); st16(actor_address+14,a.y); st32(actor_address+16,a.z);
    for (unsigned i=0;i<4;++i) st8(actor_address+116+i,a.material.rgba[i]);
    st16(actor_address+124,a.animation); st16(actor_address+126,a.cel);
    st8(actor_address+130,a.material.alpha_test); st8(actor_address+131,a.material.blend);
    st16(actor_address+132,a.rotation); st16(actor_address+134,a.pivot_x); st16(actor_address+136,a.pivot_y);
    st32(actor_address+140,std::bit_cast<std::uint32_t>(a.sx));
    st32(actor_address+144,std::bit_cast<std::uint32_t>(a.sy));
    st32(actor_address+148,a.flags);
    for (unsigned i=0;i<pose.parts.size();++i) {
        const auto &p=pose.parts[i];
        const unsigned at=asset+28+28*i;
        st16(at,p.u); st16(at+2,p.v); st16(at+4,p.x); st16(at+6,p.y);
        st32(at+8,p.size_flags); st16(at+12,p.width); st16(at+14,p.height);
        st16(at+16,p.rotation); st32(at+20,p.flags);
        st16(at+24,p.x_scale); st16(at+26,p.y_scale);
        const auto slot=0xae0000-5408+320*p.image;
        st32(slot,0xffffffff); st16(slot+16,0); st64(slot+32,0x2000000400200000ull);
    }
    st32(context,writer); st32(context+1156,sprites);
    st32(writer,sink); st32(writer+48,0);
}

void matrix_to_memory(const Matrix &m) {
    for (unsigned col=0;col<4;++col) for (unsigned row=0;row<4;++row)
        st32(context+208+16*col+4*row,std::bit_cast<std::uint32_t>(m[col][row]));
}

struct EvaluatedPart {
    std::array<at1::effect_projection::FloatCorner,4> corners{};
    unsigned count{};
};
// Test oracle only: expand the source coefficients with exact EE additions.
// Production retains the same unit mesh and evaluates these values on GPU.
EvaluatedPart evaluate(const recipe::detail::HsePartInstance &part) {
    EvaluatedPart out;out.count=part.rectangle ? 2 : 4;
    std::uint32_t status{};
    const auto axis=[&](const auto &a,unsigned corner) {
        const auto sign=[](float value,bool positive) {
            return std::bit_cast<std::uint32_t>(value)^(positive ? 0u : fp::kSign);
        };
        return std::bit_cast<float>(fp::ee::add(status,fp::ee::add(status,std::bit_cast<std::uint32_t>(a[0]),
            sign(a[1],corner&1)),sign(a[2],corner&2)));
    };
    for(unsigned i=0;i<out.count;++i) {
        const auto corner=part.rectangle && i==1 ? 3u : i;
        out.corners[i]={axis(part.x,corner),axis(part.y,corner),0};
    }
    return out;
}

unsigned compare(const recipe::Actor &actor,const hse::Pose &pose,bool sprites,Matrix context_matrix,Matrix active) {
    install(actor,pose,sprites);
    matrix_to_memory(context_matrix);
    Cpu c{};
    c.vu0.vf[0].w[3]=0x3f800000;
    for (unsigned col=0;col<4;++col) for (unsigned row=0;row<4;++row)
        c.vu0.vf[20+col].w[row]=std::bit_cast<std::uint32_t>(active[col][row]);
    set32(c.r[4],context); set32(c.r[5],actor_address); set32(c.r[6],0);
    set32(c.r[29],stack); set32(c.r[31],returned);
    c.budget=1000000;
    gen::locals.clear(); gen::packets.clear();
    gen::unit_0009(c,200,0);
    assert(c.pc==returned && c.r[29].w[0]==stack && gen::locals.size()==pose.parts.size());
    Resources resources; resources.pose=pose;
    recipe::Source source{{1728*16,1824*16,640,448},true,{},active,&resources,
                          Resources::get_pose,Resources::get_image};
    source.hse_projection=recipe::Source::HseProjection{context_matrix,sprites};
    const auto initial=source;
    model::Group group;
    group.surfaces.push_back({source.scene});
    assert(recipe::detail::append_projected_hse(group,actor,source,{}, {nullptr,trig}));
    assert(group.passes.size()==gen::packets.size());
    recipe::Input input{};
    input.author=recipe::Author::plain;
    input.mode=0; input.flags=(1u<<8)|(1u<<10); input.actor=actor;
    const auto compiled=compile_effect(input,initial);
    assert(compiled && compiled->passes.size()==group.passes.size() && compiled->surfaces.size()==1);
    for (unsigned col=0;col<4;++col) for (unsigned row=0;row<4;++row) {
        assert(std::bit_cast<std::uint32_t>((*source.projection)[col][row])==c.vu0.vf[20+col].w[row]);
        assert(std::bit_cast<std::uint32_t>(source.hse_projection->matrix[col][row])==ld32(context+208+16*col+4*row));
    }
    for (unsigned i=0;i<pose.parts.size();++i) {
        const auto local=recipe::detail::projected_hse_instance(pose,pose.parts[i],actor,sprites,{nullptr,trig});
        assert(local);const auto expanded=evaluate(*local);
        assert(expanded.count==gen::locals[i].count);
        for (unsigned j=0;j<expanded.count;++j) {
            const auto &p=expanded.corners[j];
            assert(std::bit_cast<std::uint32_t>(p.x)==gen::locals[i].corners[j].w[0]);
            assert(std::bit_cast<std::uint32_t>(p.y)==gen::locals[i].corners[j].w[1]);
            assert(std::bit_cast<std::uint32_t>(p.z)==gen::locals[i].corners[j].w[2]);
        }
    }
    for (unsigned i=0;i<group.passes.size();++i) {
        const auto &draw=std::get<model::ImageQuad>(group.passes[i]);
        const auto &production=std::get<model::ImageQuad>(compiled->passes[i]);
        assert(production.material==draw.material && production.image==draw.image);
        assert(production.source && draw.source);
        const auto &parameters=*draw.source;
        assert(production.source->x==parameters.x && production.source->y==parameters.y &&
               production.source->uv16==parameters.uv16 && production.source->projection==parameters.projection);
        const auto local=evaluate({parameters.x,parameters.y,parameters.uv16,parameters.rectangle});
        auto projector=at1::effect_projection::Projector::prepare({actor.flags,parameters.projection});
        assert(projector);const auto projected=projector->project_hse(local.corners,local.count);assert(projected);
        const auto [packet,count]=gen::packets[i];
        assert(draw.material.tint[3]==ld32(packet+44)/128.f);
        for (unsigned j=0;j<4;++j) {
            const unsigned x=count==2 ? j&1 : j,y=count==2 ? (j>>1)&1 : j;
            const auto &vertex=projected->corners[j];
            assert(vertex.x16==static_cast<int>(ld32(packet+64+32*x)));
            assert(vertex.y16==static_cast<int>(ld32(packet+68+32*y)));
            assert(vertex.z==static_cast<int>(ld32(packet+72+32*(count==2 ? 1 : j))));
            auto u0=ld32(packet+48),v0=ld32(packet+52);
            auto u=ld32(packet+48+32*x),v=ld32(packet+52+32*y);
            // A reverse interval's common repeat period applies to both
            // endpoints, including the exactly-4096 endpoint at atlas zero.
            if (u0>4096) u-=4096;
            if (v0>4096) v-=4096;
            assert(parameters.uv16[(j&1) ? 2 : 0]==static_cast<int>(u));
            assert(parameters.uv16[(j&2) ? 3 : 1]==static_cast<int>(v));
        }
    }
    return group.passes.size();
}

#ifdef AT1_PROJECTED_HSE_VULKAN
bool compare_world(effect_test::Mode5Witness &pixels, const Matrix &model, float scale_x, float scale_y, bool depth_tie) {
    constexpr unsigned owner=0x1e00000;
    const Matrix view{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    const Matrix projection{{{900,0,0,0},{0,1150,0,0},{2048,2048,61000,1},{0,0,-7000000,0}}};
    recipe::Actor actor;
    actor.image_slots.fill(17);
    actor.material={{128,128,128,128},1,0};
    actor.flags=32;actor.sx=scale_x;actor.sy=scale_y;
    const hse::Pose pose{1,0,1,0,0,{{28,0,0,17,0,0,64,64,0,94,121,4096,4096}}};
    install(actor,pose,true);
    const auto write_matrix=[](unsigned address,const Matrix &matrix) {
        for (unsigned col=0;col<4;++col) for (unsigned row=0;row<4;++row)
            st32(address+16*col+4*row,std::bit_cast<std::uint32_t>(matrix[col][row]));
    };
    write_matrix(context+80,view);
    write_matrix(context+144,projection);
    write_matrix(context+336,model);
    for (unsigned i=0;i<4;++i) st32(owner+64+4*i,std::bit_cast<std::uint32_t>(model[3][i]));

    Cpu c{};
    c.vu0.vf[0].w[3]=0x3f800000;
    set32(c.r[17],context);set32(c.r[14],context+64);set32(c.r[15],owner+64);
    gen::prepare_world(c);
    Matrix authored{};
    for (unsigned col=0;col<4;++col) for (unsigned row=0;row<4;++row)
        authored[col][row]=std::bit_cast<float>(c.vu0.vf[20+col].w[row]);

    set32(c.r[4],context);set32(c.r[5],actor_address);set32(c.r[6],0);
    set32(c.r[29],stack);set32(c.r[31],returned);
    c.budget=1000000;
    gen::locals.clear();gen::packets.clear();
    gen::unit_0009(c,200,0);
    assert(c.pc==returned && c.r[29].w[0]==stack && gen::packets.size()==1);
    const auto [packet,count]=gen::packets.front();
    assert(count==2);

    Resources resources;resources.pose=pose;resources.image->palette[0]=0xffff;
    recipe::Source source{{1728*16,1824*16,640,448},true,{},authored,&resources,
                          Resources::get_pose,Resources::get_image};
    const recipe::Source::HseProjection::World world{model,view,projection,true};
    source.hse_projection=recipe::Source::HseProjection{authored,true};
    source.world=world;
    recipe::Input input{};
    input.author=recipe::Author::plain;
    input.mode=0;input.flags=(1u<<8)|(1u<<10);input.actor=actor;
    const auto native=compile_effect(input,source);
    assert(native && native->passes.size()==1);
    auto retail=*native;
    auto &quad=std::get<model::ImageQuad>(retail.passes.front());
    quad.source.reset();
    for (unsigned i=0;i<4;++i) {
        const auto x=32*(i&1),y=32*(i>>1);
        quad.vertices[i]={int(ld32(packet+64+x)),int(ld32(packet+68+y)),int(ld32(packet+104)),
                          int(ld32(packet+48+x)),int(ld32(packet+52+y))};
    }
    if (depth_tie) assert(quad.vertices[0].z==38712);
    else assert(quad.vertices[0].x16<1728*16 && quad.vertices[0].y16==32505);
    return pixels.compare_projected_world(retail,*native,depth_tie);
}
#endif

unsigned compare_2d(const recipe::Actor &actor,const hse::Pose &pose) {
    install(actor,pose,false);
    Cpu c{};
    set32(c.r[4],actor_address);set32(c.r[29],stack);set32(c.r[31],returned);
    c.budget=1000000;
    gen::packets.clear();
    gen::unit_0009(c,146,0); // pinned 0x126328 2D author, including original sin/cos
    assert(c.pc==returned && c.r[29].w[0]==stack && gen::packets.size()==pose.parts.size());

    const geom::Transform transform{
        actor.flags&16 ? geom::Origin{actor.x,actor.y} : geom::origin_2d(actor.x,actor.y,{1728*16,1824*16}),
        actor.sx,actor.sy,actor.rotation,bool(actor.flags&2),bool(actor.flags&4)};
    std::vector<geom::Quad> quads(pose.parts.size());
    assert(geom::build(pose,transform,quads,at1::effect_trig::source));
    for (unsigned i=0;i<quads.size();++i) {
        const auto [packet,count]=gen::packets[i];
        const auto &quad=quads[i];
        assert(quad.part_offset==pose.parts[i].offset && quad.image==pose.parts[i].image);
        assert(packet>=sink && packet+176<sink+8192);
        for (unsigned j=0;j<4;++j) {
            const unsigned x=count==2 ? j&1 : j,y=count==2 ? j/2 : j;
            const auto &v=quad.vertices[j];
            assert(v.x16==static_cast<std::int32_t>(ld32(packet+64+32*x)));
            assert(v.y16==static_cast<std::int32_t>(ld32(packet+68+32*y)));
            assert(v.u16==ld32(packet+48+32*x) && v.v16==ld32(packet+52+32*y));
        }
    }
    return quads.size();
}
}

int main(int argc,char **argv) {
    assert(argc==2);
    std::ifstream f(argv[1],std::ios::binary);
    std::vector<unsigned char> elf{std::istreambuf_iterator<char>(f),{}};
    assert(elf.size()>=0x1000+9938616);
    std::copy_n(elf.begin()+0x1000,9938616,ram.begin()+0x100000);
#ifdef AT1_PROJECTED_HSE_VULKAN
    effect_test::Mode5Witness pixels;
    // Crosses the left aperture; retail's top reaches 207.5625 local Y.
    const auto viewport=compare_world(pixels,{{{0x1.5d5326p-1f,-0x1.dde458p-3f,0x1.62be22p-1f,0},
                    {0x1.240fb4p-1f,0x1.867cbcp-1f,-0x1.382dcap-2f,0},
                    {-0x1.d44204p-2f,0x1.34da44p-1f,0x1.4e9228p-1f,0},
                    {-0x1.c47888p+6f,-0x1.29b984p+3f,0x1.6b4b48p+8f,1}}},
                  0x1.09764cp+1f,0x1.18ca46p+1f,false);
    // Retail Z reaches the depth test's equality boundary at 38712.
    const auto depth=compare_world(pixels,{{{0x1.d6d9d4p-1f,-0x1.22e722p-3f,0x1.76fd8p-2f,0},
                    {-0x1.298bcp-7f,0x1.d948eap-1f,0x1.8681b2p-2f,0},
                    {-0x1.921a88p-2f,-0x1.6a86e4p-2f,0x1.b2963cp-1f,0},
                    {0x1.085442p+6f,-0x1.6f44aep+5f,0x1.13889p+8f,1}}},
                  0x1.76ff8cp+0f,0x1.085398p+0f,true);
    assert(viewport && depth);
    return 0;
#endif
    // Exhaust the entire source integer-angle domain, including the actor
    // pivot rotation and mirrored part rotation plus quarter-turn bias.
    for (int units=-100000;units<=100000;++units) {
        std::uint32_t status{};
        const auto angle=std::bit_cast<float>(fp::ee::mul(status,fp::cvt_s_w(
            std::bit_cast<std::uint32_t>(units)),0x3ac90fd8));
        unsigned clocks{};
        const auto native=at1::effect_trig::turn(angle);
        const auto original=trig(&clocks,angle);
        assert(native && original);
        if (std::bit_cast<std::uint32_t>(native->angle.sin)!=std::bit_cast<std::uint32_t>(original->sin) ||
            std::bit_cast<std::uint32_t>(native->angle.cos)!=std::bit_cast<std::uint32_t>(original->cos) ||
            native->clocks!=clocks) {
            std::cerr<<"trig mismatch units="<<units<<" native="<<std::hex
                <<std::bit_cast<std::uint32_t>(native->angle.sin)<<','<<std::bit_cast<std::uint32_t>(native->angle.cos)
                <<" source="<<std::bit_cast<std::uint32_t>(original->sin)<<','
                <<std::bit_cast<std::uint32_t>(original->cos)<<std::dec<<" clocks="<<native->clocks<<'/'<<clocks<<'\n';
            std::abort();
        }
    }
    assert(!at1::effect_trig::sample(nullptr,std::bit_cast<float>(0x43490f81u)));
    assert(!at1::effect_trig::sample(nullptr,std::bit_cast<float>(0x7fc00000u)));
    recipe::Actor actor;
    actor.animation_table=descriptor; actor.animation=0; actor.cel=0;
    actor.x=321; actor.y=217; actor.z=900; actor.sx=actor.sy=1;
    actor.image_slots.fill(17); actor.material={{103,128,149,128},1,0}; actor.flags=32;
    actor.pivot_x=5; actor.pivot_y=-9;
    hse::Pose pose{1,0,1,3,-5,{{28,0,0,17,7,11,91,73,0,67,91,4096,4096}}};
    Matrix base{{{1,0,0.125f,0},{0,1,-0.25f,0},{0,0,1,0},{2048,2048,32000,1}}};
    Matrix camera=base;
    camera[0][0]=.75f; camera[1][1]=1.25f;
    unsigned cases=0,quads=0;
    for (bool sprites:{false,true}) for (unsigned actor_flip=0;actor_flip<4;++actor_flip)
    for (unsigned part_flip=0;part_flip<4;++part_flip) for (unsigned fade:{0u,8u,511u,1016u})
    for (auto scale:std::array<std::array<float,2>,4>{{{1,1},{.625f,1.25f},{-1,.75f},{1.5f,-.5f}}})
    for (int rotation:{0,4095,327,-213}) {
        actor.flags=32|actor_flip*2; actor.sx=scale[0]; actor.sy=scale[1]; actor.rotation=rotation;
        pose.parts[0].flags=part_flip|fade; pose.parts[0].rotation=0;
        quads+=compare(actor,pose,sprites,base,camera); ++cases;
    }
    // A scaled direct part leaves a new camera for following direct calls.
    // Validate the source's cumulative context composition, not a reset for
    // each actor or an implicit restoration of the original dispatcher VU.
    auto evolving=base;
    for (auto scale:std::array<std::array<float,2>,3>{{{.75f,1.25f},{1,1},{1.5f,.625f}}}) {
        actor.sx=scale[0]; actor.sy=scale[1]; actor.flags=32; actor.rotation=0;
        pose.parts[0].flags=0;
        quads+=compare(actor,pose,false,evolving,evolving); ++cases;
        if (actor.sx!=1 || actor.sy!=1) evolving=*at1::effect_projection::scale_hse_matrix(evolving,actor.sx,actor.sy);
    }
    // The low-level geometry API still requires an explicit exact feed;
    // production compilation supplies the verified value-only implementation.
    pose.parts[0].rotation=327;
    assert(!recipe::detail::projected_hse_instance(pose,pose.parts[0],actor,false));

    // Exercise the 2D build-local angle reuse with authored RAM records in
    // this existing raw-AOT fixture. No archive, retained run or image data
    // is needed: the original writer supplies the exact XYUV oracle.
    hse::Pose geometry{1,0,1,3,-5,{}};
    constexpr std::array<unsigned,12> rotations{0,513,513,0,513,4609,513,4095,4096,32767,32768,65535};
    for (unsigned i=0;i<rotations.size();++i) {
        auto part=pose.parts.front();
        part.offset=28+28*i;part.flags=i%4;part.rotation=rotations[i];
        part.x_scale=i%3 ? 4096 : -2048;part.y_scale=3072;
        geometry.parts.push_back(part);
    }
    unsigned geometry_cases=0,geometry_quads=0;
    for (const std::int16_t turn:{-32768,-4097,-4096,-1,0,17,4095,4096,32767})
    for (unsigned flips=0;flips<4;++flips)
    for (const bool direct:{false,true})
    for (auto scale:std::array<std::array<float,2>,3>{{{1,1},{.625f,1.25f},{-.625f,1.25f}}}) {
        actor.flags=flips*2+(direct ? 16 : 0);actor.rotation=turn;
        actor.sx=scale[0];actor.sy=scale[1];
        geometry_quads+=compare_2d(actor,geometry);++geometry_cases;
    }
    std::cout<<"projected HSE retail: "<<cases<<" source calls, "<<quads
             <<" matching float corners/XYZ/UV/fades and active/context matrices; "
             <<"200001 native sin/cos pairs match retail bits; "
             <<geometry_cases<<" 2D source calls, "<<geometry_quads<<" matching XYUV quads\n";
}
