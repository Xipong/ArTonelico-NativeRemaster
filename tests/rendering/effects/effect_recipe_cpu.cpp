#include "at1/effect_recipe_compiler.hpp"

#ifdef AT1_RECIPE_RETAIL
#ifdef AT1_RECIPE_MODE5
#include "at1_effect_graph_cut.hpp"
#endif
#include "effect_recipe_retail_harness.inc"
#include "../../fixtures/retail_ee_image.hpp"
#endif
#if defined(AT1_RECIPE_WAVE_FAMILY) || defined(AT1_RECIPE_PLAIN)
#include "at1_effect_recipe_binding.hpp"
#endif

#include <cassert>
#include <cstring>

namespace recipe=at1::effect_recipe;
namespace model=at1::effect_author;
namespace hse=at1::hse_source;

#ifdef AT1_WAVE_FAMILY_VULKAN
#include "effect_wave_family_vulkan.hpp"
#endif

// Independent test-only expansion of source instance parameters. Production
// never calls the CPU projector; Vulkan comparisons below render the original
// resident descriptor, while this checks the source arithmetic against AOT.
static at1::effect_projection::Matrix source_matrix(const model::ImageQuad::Source &t) {
    const auto product=[](const auto &m,const auto &v) {
        std::array<float,4> out{};
        for(unsigned row=0;row<4;++row) {
            auto a=ps2::fp::mul(std::bit_cast<std::uint32_t>(m[0][row]),std::bit_cast<std::uint32_t>(v[0]));
            for(unsigned c=1;c<4;++c)a=ps2::fp::add(a,ps2::fp::mul(std::bit_cast<std::uint32_t>(m[c][row]),std::bit_cast<std::uint32_t>(v[c])));
            out[row]=std::bit_cast<float>(a);
        }
        return out;
    };
    auto matrix=t.model;
    if(t.billboard)matrix[3]=product(t.view,matrix[3]);
    else for(unsigned col=0;col<4;++col)matrix[col]=product(t.view,t.model[col]);
    for(auto &col:matrix)col=product(t.projection,col);
    return matrix;
}

static model::SurfaceDraw expanded_surface(model::SurfaceDraw draw) {
    if(!draw.resident)return draw;
    const auto r=*draw.resident;const auto &t=r.transform;
    auto projector=at1::effect_projection::Projector::prepare({32,source_matrix(t)});assert(projector);
    std::uint32_t fcr{};
    const auto word=[](float x){return std::bit_cast<std::uint32_t>(x);};
    const auto value=[](std::uint32_t x){return std::bit_cast<float>(x);};
    const auto add=[&](float a,float b){return value(ps2::fp::ee::add(fcr,word(a),word(b)));};
    const auto mul=[&](float a,float b){return value(ps2::fp::ee::mul(fcr,word(a),word(b)));};
    const auto local=[&](unsigned corner) {
        return at1::effect_projection::Corner{int(add(add(t.x[0],corner&1 ? t.x[1] : -t.x[1]),corner&2 ? t.x[2] : -t.x[2])),
            int(add(add(t.y[0],corner&1 ? t.y[1] : -t.y[1]),corner&2 ? t.y[2] : -t.y[2])),int(t.x[3])};
    };
    const auto append=[&](auto diagonal,int u0,int v0,int u1,int v1) {
        const auto p=projector->project(diagonal);assert(p);
        draw.sprites.push_back({{{{p->diagonal[0].x16,p->diagonal[0].y16,p->diagonal[0].z,u0,v0},
            {p->diagonal[1].x16,p->diagonal[1].y16,p->diagonal[1].z,u1,v1}}},p->culled});
    };
    if(r.wave[3]>0) {
        const auto count=int(r.wave[3]);
        for(int i=0;i<count;++i) {
            auto angle=add(r.wave[0],mul(float(i-128),r.wave[1]));
            constexpr float pi=3.141592025756836f;
            if(angle>=pi)angle=add(angle,-2*pi);else if(angle< -pi)angle=add(angle,2*pi);
            const int offset=int(mul(r.wave[2],std::sin(angle)));
            const int x=int(r.box[0])+(r.horizontal ? offset : i),y=int(r.box[1])+(r.horizontal ? i : offset);
            const std::array<at1::effect_projection::Corner,2> diagonal{{{x,y,int(t.x[3])},
                {x+(r.horizontal ? int(r.box[2]) : 1),y+(r.horizontal ? 1 : int(r.box[3])),int(t.x[3])}}};
            const auto uv=i*256/count*16+8;
            append(diagonal,r.horizontal ? 8 : uv,r.horizontal ? uv : 8,
                r.horizontal ? 4104 : uv+16,r.horizontal ? uv+16 : 4104);
        }
    } else if(t.rectangle) {
        append(std::array{local(0),local(3)},t.uv16[0],t.uv16[1],t.uv16[2],t.uv16[3]);
    } else {
        const auto p=projector->project_quad({local(0),local(1),local(2),local(3)});assert(p);
        model::SurfaceDraw::Quad q{};q.culled=p->culled;
        for(unsigned i=0;i<4;++i)q.vertices[i]={p->corners[i].x16,p->corners[i].y16,p->corners[i].z,
            t.uv16[i&1 ? 2 : 0],t.uv16[i&2 ? 3 : 1]};
        draw.quads.push_back(q);
    }
    draw.resident.reset();return draw;
}

#ifdef AT1_RECIPE_RETAIL
static void bind_source_camera(ps2::Cpu &c,const recipe::Source &source,std::uint32_t effect) {
    using namespace ps2;
    constexpr auto owner=0x60000u,context=0xd01850u;
    st32(c.r[29].w[0],owner);st32(owner+3812,effect);st8(owner+26,1);st32(owner+180,effect);
    std::memset(g_ram+owner+48,0,32);set32(c.r[17],context);
    at1::effect_projection::Matrix identity{};for(unsigned i=0;i<4;++i)identity[i][i]=1;
    std::memcpy(g_ram+context+80,&identity,sizeof identity);
    std::memcpy(g_ram+context+336,&identity,sizeof identity);
    std::memcpy(g_ram+context+144,&*source.projection,sizeof identity);
    std::memcpy(g_ram+context+208,&*source.projection,sizeof identity);
}
#endif

struct Resources {
    // Three authored cels; the distinct selected indices test selection
    // rather than a resolver returning the same geometry for any request.
    std::array<std::uint8_t,132> bytes{};
    std::shared_ptr<hse::IndexedImage> atlas=std::make_shared<hse::IndexedImage>();
};

static recipe::Source source(Resources &res) {
    return {{1728*16,1824*16,640,448},true,model::Scissor{31,19,610,411},
        at1::effect_projection::Matrix{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{2048,2048,0,1}}},
        &res,
        [](void *p,const recipe::Actor &a) -> std::shared_ptr<const hse::Pose> {
            assert(a.animation==0 && a.animation_table==0x14000);
            auto pose=hse::pose(static_cast<Resources*>(p)->bytes,a.cel,a.image_slots);
            return pose ? std::make_shared<const hse::Pose>(std::move(*pose)) : nullptr;
        },
        [](void *p,std::uint16_t i) -> std::shared_ptr<const hse::IndexedImage> {
            assert(i==11);
            return static_cast<Resources*>(p)->atlas;
        }};
}

template<class T, std::size_t N> static void put(std::array<std::uint8_t,N> &a,unsigned off,T v) {
    using Word=std::conditional_t<sizeof(T)==8,std::uint64_t,std::conditional_t<sizeof(T)==4,std::uint32_t,
        std::conditional_t<sizeof(T)==2,std::uint16_t,std::uint8_t>>>;
    const auto w=std::bit_cast<Word>(v);
    for (unsigned i=0;i<sizeof(T);++i) a[off+i]=w>>(8*i);
}

struct Snapshot {
    std::array<std::uint8_t,264> effect{};
    std::array<std::uint8_t,160> actor{};
    Snapshot() {
        put(effect,8,0x13000u); put(effect,20,17u); put(effect,256,std::uint64_t{0x1000000000000517});
        put(effect,44,std::int8_t{3}); put(effect,40,std::uint8_t{3});
        put(effect,45,std::uint8_t{80}); put(effect,46,std::uint8_t{0}); put(effect,47,std::uint8_t{1});
        for (unsigned i=0;i<3;++i) {
            put(effect,56+4*i,7+2*static_cast<int>(i)); put(effect,88+4*i,17+static_cast<int>(i)*13);
            put(effect,120+4*i,0.5f); put(effect,152+4*i,0.25f);
        }
        put(actor,8,0x14000u); put(actor,12,std::int16_t{76}); put(actor,14,std::int16_t{94});
        put(actor,16,0x9e4); put(actor,52,std::int16_t{11}); put(actor,116,0x53007f11u);
        put(actor,122,std::uint8_t{2}); put(actor,126,std::int16_t{1}); put(actor,131,std::uint8_t{1});
        put(actor,140,1.f); put(actor,144,0.5f); put(actor,148,0x21u);
    }
};

static Resources resources() {
    Resources res;
    auto &b=res.bytes;
    std::memcpy(b.data(),"HSE",3); b[3]=b[4]=3; put(b,8,std::uint16_t{3});
    for (unsigned i=0;i<3;++i) {
        put(b,12+i*10,std::uint16_t(i)); put(b,14+i*10,std::uint16_t(9+i));
        put(b,18+i*10,std::int16_t(3+i)); b[44+i]=1;
        put(b,48+28*i+12,std::uint16_t{8}); put(b,48+28*i+14,std::uint16_t{8});
        put(b,48+28*i+24,std::int16_t{4096}); put(b,48+28*i+26,std::int16_t{4096});
    }
    res.atlas->indices.resize(65536,7);
#ifdef AT1_WAVE_FAMILY_VULKAN
    res.atlas->palette[7]=0x83ff;
    res.atlas->palette[8]=0xfc10;
    for (unsigned y=0;y<256;++y) for (unsigned x=0;x<256;++x)
        res.atlas->indices[y*256+x]=7+((x/2+y/2)&1);
    for (unsigned i=0;i<3;++i) {
        put(b,48+28*i+12,std::uint16_t{32});
        put(b,48+28*i+14,std::uint16_t{32});
    }
#endif
    return res;
}

#ifdef AT1_RECIPE_RETAIL
namespace retail_fixture {
// Keep even the wider vertical half-layout output clear of gp-relative globals.
constexpr unsigned owner=0x18000, actor=0x13000, sp=0x1000000, buffer=0x200000;

ps2::Cpu retail_cpu(const recipe::Source &src, unsigned flags, bool scene_output=true) {
    using namespace ps2;
    constexpr unsigned gp=0x40000;
    st32(gen::queue,buffer);
    st32(gen::queue+48,0);
    st32(0xd01850,gen::queue);
    st8(gp-26616,scene_output);
    st8(gp-26615,flags&0x200 ? 1 : 0);
    st16(gp-26614,256);
    st16(gp-26612,256);
    st8(gp-26610,8);
    st8(gp-26609,8);
    st16(gp-26608,1);
    st16(gp-26606,31);
    st16(gp-26604,19);
    st16(gp-26602,610);
    st16(gp-26600,411);
    Cpu c{};
    c.budget=1000000;
    std::memcpy(c.vu0.vf+20,&*src.projection,sizeof(*src.projection));
    c.vu0.vf[0].w[3]=std::bit_cast<std::uint32_t>(1.f);
    set32(c.r[16],owner);
    set32(c.r[29],sp);
    set32(c.r[28],gp);
    return c;
}

struct AuthorCapture {
    Resources &resources;
    std::optional<model::Group> group{};

    auto scope() {
        return ps2::at1_effect_author::ScopedCapture({this,
            [](void *p,std::uint16_t ordinal) noexcept -> std::shared_ptr<const hse::IndexedImage> {
                assert(ordinal==11);
                return static_cast<AuthorCapture*>(p)->resources.atlas;
            },
            [](void *p,model::Group &&group) noexcept {
                static_cast<AuthorCapture*>(p)->group=std::move(group);
            }});
    }
};
} // namespace retail_fixture
#endif

#if defined(AT1_RECIPE_RETAIL) && (defined(AT1_RECIPE_PLAIN) || defined(AT1_RECIPE_MODE5))
static void equal_atlases(const model::Group &a,const model::Group &b) {
    assert(a.images.size()==b.images.size());
    for (std::size_t i=0;i<a.images.size();++i) {
        const auto &x=a.images[i], &y=b.images[i];
        assert(x.ordinal==y.ordinal && x.sampling==y.sampling && x.linear==y.linear);
        const auto &u=std::get<model::Image::Indexed>(x.pixels);
        const auto &v=std::get<model::Image::Indexed>(y.pixels);
        assert(u && v && u->palette==v->palette && u->indices==v->indices);
    }
}

static void equal_paint(const model::HseDraw &a,const model::HseDraw &b) {
    assert(a.material==b.material && a.depth==b.depth && a.color_mask==b.color_mask);
    assert(a.projection.has_value()==b.projection.has_value());
    const auto &x=a.transform, &y=b.transform;
    assert(x.origin.x16==y.origin.x16 && x.origin.y16==y.origin.y16);
    assert(x.x_scale==y.x_scale && x.y_scale==y.y_scale);
    assert(x.rotation==y.rotation && x.flip_x==y.flip_x && x.flip_y==y.flip_y);
    const auto &u=*a.pose, &v=*b.pose;
    assert(u.cel_count==v.cel_count && u.group==v.group && u.duration==v.duration);
    assert(u.x==v.x && u.y==v.y && u.parts==v.parts);
}
#endif

#ifdef AT1_RECIPE_MODE5
#include "at1/effect_mode5_recipe.hpp"
#include "effect_mode5_recipe_cpu.inc"
#endif

#ifdef AT1_RECIPE_PLAIN
#include "at1/effect_plain_recipe.hpp"
#include "effect_plain_recipe_cpu.inc"
#endif

static void layer_identity_test() {
    Snapshot input;
    put(input.effect,20,1u);
    put(input.effect,44,std::int8_t{2});
    put(input.effect,45,std::uint8_t{128});
    put(input.effect,46,std::uint8_t{128});
    put(input.actor,119,std::uint8_t{128});
    put(input.actor,126,std::int16_t{0});
    auto res=resources();
    auto src=source(res);
    src.hse_projection=recipe::Source::HseProjection{*src.projection,true};
    src.hse_motion={7,2};
    const auto layers=[&] {
        const auto in=recipe::read_layered(input.effect,input.actor);
        assert(in);
        const auto group=recipe::compile_layered(*in,src);
        assert(group);
        std::vector<unsigned> result;
        std::uint64_t part{};
        for (const auto &pass:group->passes) {
            if (const auto *quad=std::get_if<model::ImageQuad>(&pass)) {
                assert(quad->source && quad->motion_lifetime==7 && quad->motion_part);
                if (!part) part=quad->motion_part;
                assert(part==quad->motion_part);
                result.push_back(quad->source->motion_layer);
            } else if (const auto *surface=std::get_if<model::SurfaceDraw>(&pass)) {
                assert(surface->resident);
                result.push_back(surface->resident->transform.motion_layer);
            }
        }
        assert(part);
        return result;
    };
    // Two leading layers and the middle draw all display the same cel.
    // The lower-alpha trailing layers use surfaces instead of direct HSE.
    const auto all=layers();
    assert(all.size()==5);
    for (auto layer:all) assert(layer && std::ranges::count(all,layer)==1);
    put(input.effect,45,std::uint8_t{0});
    assert((layers()==std::vector<unsigned>{all[1],all[2],all[4]}));
}

static void cpu_test() {
    Snapshot input;
    auto res=resources();
    auto src=source(res);
    auto read=[&]{return recipe::read_wave(input.effect,input.actor);};
    auto in=read();
    assert(in && in->count==3 && in->actor.image_slots[0]==11);
    using Blend = model::Material::Blend;
    const auto high=recipe::SourceMaterial{{255,64,0,255},3,255}.resolve();
    assert(high && (*high==model::Material{{255/128.f,0.5f,0,1},Blend::additive}));
    auto plan=recipe::plan_wave(*in,true);
    assert(plan && plan->leading.paint && plan->middle.paint && plan->trailing.paint);
    assert(!plan->reset_first_wave && plan->publish_middle_alpha==83);
    const auto &a=plan->leading.waves[0];
    const auto &b=plan->middle.waves[0];
    assert(plan->leading.waves.size()==2 && plan->middle.waves.size()==1 && plan->trailing.waves.size()==1);
    assert(a.actor.cel==1 && a.actor.material.rgba[3]==80 && a.actor.material.blend==3);
    assert(a.phase==17 && a.amplitude==7 && a.actor.sx==0.5f && a.actor.sy==0.125f);
    assert(plan->leading.waves[1].actor.cel==0 && plan->leading.waves[1].phase==43);
    assert(b.actor.material.blend==1 && b.actor.sx==1.f && b.actor.sy==0.5f);
    assert(plan->trailing.waves[0].actor.material.rgba[3]==40);
    auto group=recipe::Compiler::compile(*in,src);
    assert(group && group->images.size()==1);
    const auto &p=std::get<model::HseDraw>(group->passes[1]);
    assert(p.pose->duration==10 && p.transform.origin.y16==2144*16);
    assert(p.material==model::Material{});
    for (const auto &[index,n]: {std::pair{2u,1u},std::pair{4u,2u},std::pair{5u,3u}}) {
        const auto w=expanded_surface(std::get<model::SurfaceDraw>(group->passes[index]));
        assert(w.source==p.target && w.target==0 && w.sprites.size()==(n==2 ? 128 : 32));
        assert((w.material==model::Material{{17/128.f,127/128.f,0,(n==1 ? 80 : n==2 ? 83 : 40)/128.f},
            n==2 ? Blend::source_over : Blend::additive}));
        assert(w.sprites[0].vertices[0].u16==8 && w.sprites[0].vertices[0].v16==8);
        assert(w.sprites[0].vertices[1].u16==4104 && w.sprites[0].vertices[1].v16==24);
        assert(w.scissor && w.scissor->left==31);
    }
    auto unsupported=*in;
    unsupported.blend=2;
    assert(!recipe::Compiler::compile(unsupported,src));
    auto moved=src;
    (*moved.projection)[3][0]+=20.f;
    auto shifted=recipe::Compiler::compile(*in,moved);
    assert(shifted && expanded_surface(std::get<model::SurfaceDraw>(shifted->passes[2])).sprites[0].vertices[0].x16==
        expanded_surface(std::get<model::SurfaceDraw>(group->passes[2])).sprites[0].vertices[0].x16+20*16);
    moved.projection.reset();
    assert(!recipe::Compiler::compile(*in,moved));
    res.atlas->indices.clear();
    assert(!recipe::Compiler::compile(*in,src));
    put(input.effect,256,std::uint64_t{0x7500}); // bit 13 forces 128; bit 12 suppresses wrappers
    put(input.effect,44,std::int8_t{0});
    in=read(); plan=recipe::plan_wave(*in,true);
    assert(plan->reset_first_wave && plan->dispatcher_bracket && plan->publish_middle_alpha==128);
    assert(!plan->leading.paint && !plan->trailing.paint && plan->middle.waves[0].phase==0 && plan->middle.waves[0].amplitude==0);
    put(input.effect,44,std::int8_t{-1});
    in=read(); plan=recipe::plan_wave(*in,true);
    assert(!plan->reset_first_wave && plan->middle.waves[0].phase==17 && plan->middle.waves[0].amplitude==7);
    plan=recipe::plan_wave(*in,false);
    assert(plan->middle.paint && plan->middle.waves.empty());
    put(input.actor,119,std::uint8_t{0}); put(input.effect,256,std::uint64_t{0x500});
    in=read(); plan=recipe::plan_wave(*in,true);
    assert(plan->publish_middle_alpha && *plan->publish_middle_alpha==0 && !plan->middle.paint);
    put(input.effect,44,std::int8_t{9}); assert(!read());
    put(input.effect,44,std::int8_t{8}); assert(read());
    put(input.effect,20,5u); assert(!read());
}


static void family_test() {
    auto res=resources();
    auto src=source(res);
    for (std::uint32_t mode=0;mode<40;++mode) for (const auto subtype:{0u,1u,2u,0xffffffffu}) {
        Snapshot input;
        put(input.effect,20,mode); put(input.effect,24,subtype);
        const bool horizontal=mode==3 || mode==12 || mode==17 || mode==18 || mode==21 || (mode==10 && subtype<2);
        const bool vertical=mode==4 || mode==19 || mode==20;
        const auto state=recipe::read_wave(input.effect,input.actor);
        assert(bool(state)==(horizontal || vertical));
        if (!state) continue;
        assert(state->mode==mode && state->subtype==subtype);
        const auto plan=recipe::plan_wave(*state,true);
        const auto group=recipe::Compiler::compile(*state,src);
        assert(plan && group);
        assert(plan->leading.waves[0].axis==(vertical ? at1::effect_wave::Axis::vertical_bands : at1::effect_wave::Axis::horizontal_bands));
        const auto draw=expanded_surface(std::get<model::SurfaceDraw>(group->passes[2]));
        assert(draw.sprites.size()==(vertical ? 128u : 32u));
        assert(draw.sprites[0].vertices[1].u16==(vertical ? 24 : 4104));
        assert(draw.sprites[0].vertices[1].v16==(vertical ? 4104 : 24));
    }
    Snapshot input;
    auto state=*recipe::read_wave(input.effect,input.actor);
    state.mode=10; state.subtype=2;
    assert(!recipe::plan_wave(state,true) && !recipe::Compiler::compile(state,src));
}

#ifdef AT1_RECIPE_RETAIL
static void retail_test(const char *elf, [[maybe_unused]] const char *artifacts) {
    using namespace ps2;
    ee_fixture::load_retail_payload(elf,g_ram);
    using namespace retail_fixture;
    constexpr unsigned table=0x14000, start=0x15000, parts=0x16000;
    auto res=resources();
    auto src=source(res);
    std::memcpy(g_ram+start,res.bytes.data(),res.bytes.size());
    st8(table,3); st32(table+4,start+12); st32(table+12,table+32); st32(table+16,parts);
    for (unsigned i=0;i<3;++i) { st8(table+32+i,1); st32(parts+4*i,start+48+28*i); }
#if defined(AT1_RECIPE_WAVE_FAMILY) || defined(AT1_RECIPE_PLAIN)
    namespace binding=at1_effect_recipe_binding;
    namespace assets=at1_native_effect_assets;
    assets::Session session;
    std::array<std::uint8_t,66080> tim{};
    constexpr std::array<std::uint8_t,20> header{16,0,0,0,9,0,0,0,12,2,0,0,0,0,0,0,0,1,1,0};
    constexpr std::array<std::uint8_t,12> image{12,0,1,0,0,0,0,0,128,0,0,1};
    std::copy(header.begin(),header.end(),tim.begin());
    std::copy(image.begin(),image.end(),tim.begin()+532);
    for (unsigned i=0;i<256;++i) put(tim,20+2*i,res.atlas->palette[i]);
    std::copy(res.atlas->indices.begin(),res.atlas->indices.end(),tim.begin()+544);
    assert(session.acquire(assets::ImageId{11},tim));
    // Relocations published by the retail HSE loader, with one owned
    // animation, three independently selected cels and an immutable TIM lease.
    constexpr unsigned arena=0x17000, allocations=0x19000, registry=0xc265e0;
    st16(registry,2); st32(registry+4,table); st32(registry+8,arena);
    st32(registry+12,allocations); st16(registry+16,1); st32(allocations,start);
    st8(table+8,3); st32(table+12,arena+516); st32(table+16,arena+4);
    for (unsigned i=0;i<3;++i) { st8(arena+516+i,1); st32(arena+4+4*i,start+48+28*i); }
#endif
#if defined(AT1_RECIPE_PLAIN)
    plain_retail_test(res,src,session);
#elif defined(AT1_RECIPE_MODE5)
    mode5_retail_test(res,src);
#else
#ifdef AT1_WAVE_FAMILY_VULKAN
    effect_test::FamilyWitness pixels;
#endif
#ifdef AT1_RECIPE_WAVE_FAMILY
    constexpr std::pair<std::uint32_t,std::uint32_t> modes[]={{3,0},{4,0},{12,19},{17,0},{18,0xffffffffu},{19,8},{20,3},{21,4},{10,0},{10,1}};
#else
    constexpr std::pair<std::uint32_t,std::uint32_t> modes[]={{17,0}};
#endif
    unsigned cases=0;
    for (const auto [mode,subtype]:modes)
    for (unsigned flags: {0x500u,0x700u,0x2700u,0x1700u,0xf00u,0x100u,0x4500u}) {
        for (const auto n: {std::int8_t{-1},std::int8_t{0},std::int8_t{3}}) {
            ++cases;
            Snapshot input;
            put(input.effect,20,mode); put(input.effect,24,subtype);
#ifdef AT1_WAVE_FAMILY_VULKAN
            for (unsigned i=0;i<3;++i) {
                put(input.effect,120+4*i,1.f);
                put(input.effect,152+4*i,1.f);
            }
#endif
            put(input.effect,44,n); put(input.effect,256,std::uint64_t{0x1000000000000017}|flags);
            if (flags==0x4500) put(input.actor,119,std::uint8_t{0});
            (*src.projection)[3][0]= flags==0x2700 ? 1000.f : 2048.f;
            std::memcpy(g_ram+owner,input.effect.data(),input.effect.size());
            std::memcpy(g_ram+actor,input.actor.data(),input.actor.size());
            auto state=recipe::read_wave(input.effect,input.actor);
            assert(state);
            const auto plan=recipe::plan_wave(*state,src.scene_output);
            auto compiled=recipe::Compiler::compile(*state,src);
            assert(compiled && ld32(owner+88)==17 && ld8(owner+256)==0x17);
            auto c = retail_cpu(src, flags);
#ifdef AT1_RECIPE_WAVE_FAMILY
            // The source caller reaches the hook after the dispatcher has
            // pushed its 16-byte frame. Binding runs before the first original
            // author instruction and cannot borrow its future stack copies.
            auto bind_cpu=c;
            set32(bind_cpu.r[4],owner); set32(bind_cpu.r[29],sp-16);
            set32(bind_cpu.r[5],recipe::horizontal_wave_mode(mode,subtype) ? 1 : 0);
            st64(sp-8,0x130448);
            bind_source_camera(bind_cpu,src,owner);
            auto bound=binding::bind_wave(bind_cpu,{src.scene,src.scissor},session);
            assert(bound.value && bound.value->input.mode==mode && bound.value->input.subtype==subtype);
            assert(std::memcmp(g_ram+owner,input.effect.data(),input.effect.size())==0);
            assert(std::memcmp(g_ram+actor,input.actor.data(),input.actor.size())==0);
            auto wrong_axis=bind_cpu; wrong_axis.r[5].d[0]^=1;
            assert(binding::bind_wave(wrong_axis,{src.scene,src.scissor},session).refusal==binding::Refusal::call);
            compiled=std::move(bound.value->group);
#endif
            AuthorCapture observed{res};
            {
                auto witness = observed.scope();
#ifdef AT1_RECIPE_WAVE_FAMILY
                set32(c.r[4],owner); set32(c.r[31],0x130448);
                gen::unit_001F(c,183,0); // actual dispatcher and ELF jump table
                assert(c.pc==0x130448 && c.r[29].w[0]==sp);
#else
                gen::unit_001F(c,196,0); // retail slot for L_0017F23C (mode 17)
                assert(c.pc==0x17f270 && c.r[29].w[0]==sp);
#endif
            }
            assert(ld32(owner+88)==(plan->reset_first_wave ? 0u : 17u));
            assert(ld32(owner+56)==(plan->reset_first_wave ? 0u : 7u));
            assert(ld64(owner+256)==((state->flags&~0xffULL)|static_cast<unsigned>(plan->publish_middle_alpha.value_or(0x17))));
            if (compiled->passes.empty()) { assert(!observed.group); continue; }
            assert(observed.group && ld32(gen::queue)>buffer);
            const auto &cleared=std::get<model::Clear>(compiled->passes[0]);
            const auto &painted=std::get<model::HseDraw>(compiled->passes[1]);
            assert(painted.target==cleared.target);
            model::SurfaceId original_source{};
            auto consumer=compiled->passes.begin()+2;
            for (const auto &pass:observed.group->passes) {
                if (const auto *clear=std::get_if<model::Clear>(&pass)) {
                    original_source=clear->target;
                    assert(clear->rgba==cleared.rgba && clear->rgba8_exact==cleared.rgba8_exact);
                    assert(observed.group->surfaces[original_source].clip==compiled->surfaces[cleared.target].clip);
                } else if (const auto *paint=std::get_if<model::HseDraw>(&pass)) {
                    const auto &p=painted;
                    const auto &q=*paint;
                    assert(q.target==original_source && p.pose->duration==q.pose->duration && p.material==q.material);
                    assert(p.pose->group==q.pose->group && p.pose->parts.size()==q.pose->parts.size());
                    assert(p.transform.origin.y16==q.transform.origin.y16 && p.transform.y_scale==q.transform.y_scale);
                } else {
                    assert(consumer!=compiled->passes.end());
                    const auto a=expanded_surface(std::get<model::SurfaceDraw>(*consumer++));
                    const auto b=expanded_surface(std::get<model::SurfaceDraw>(pass));
                    assert(a.source==painted.target && b.source==original_source && a.material==b.material);
                    assert(a.scissor && b.scissor && a.scissor->top==b.scissor->top);
                    assert(a.wave->axis==b.wave->axis && a.wave->phase_degrees==b.wave->phase_degrees && a.wave->amplitude==b.wave->amplitude);
                    assert(a.sprites.size()==b.sprites.size());
                    for (unsigned j=0;j<a.sprites.size();++j) {
                        assert(a.sprites[j].culled==b.sprites[j].culled);
                        for (unsigned k=0;k<2;++k) {
                            const auto &u=a.sprites[j].vertices[k], &v=b.sprites[j].vertices[k];
                            assert(u.u16==v.u16 && u.v16==v.v16);
                            // Observer keeps local instead of projected XYZ
                            // for strips the original projector culls.
                            if (!a.sprites[j].culled) assert(u.x16==v.x16 && u.y16==v.y16 && u.z==v.z);
                        }
                    }
                }
            }
            assert(consumer==compiled->passes.end());
#ifdef AT1_WAVE_FAMILY_VULKAN
            pixels.compare(*observed.group,*compiled,state->mode,state->subtype);
#endif
        }
    }
    std::printf("wave recipe retail differential: %u cases, %zu source mode/subtype identities\n",cases,std::size(modes));
#endif
}
#endif

int main(int argc,char **argv) {
    cpu_test();
    layer_identity_test();
    family_test();
#ifdef AT1_RECIPE_MODE5
    mode5_cpu_test();
#endif
#ifdef AT1_RECIPE_RETAIL
#ifdef AT1_RECIPE_CONTINUATION
    assert(argc==3);
    retail_test(argv[1],argv[2]);
#else
    assert(argc==2);
    retail_test(argv[1],nullptr);
#endif
#else
    (void)argc; (void)argv;
#endif
}
