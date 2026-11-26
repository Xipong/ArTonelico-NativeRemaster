#include "at1/effect_recipe.hpp"

#ifdef AT1_RECIPE_RETAIL
#include "effect_recipe_retail_harness.inc"
#endif

#include <cassert>
#include <cstring>

namespace recipe=at1::effect_recipe;
namespace model=at1::effect_author;
namespace hse=at1::hse_source;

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
        [](void *p,const recipe::Actor &a) -> std::optional<hse::Pose> {
            assert(a.animation==0 && a.animation_table==0x14000);
            return hse::pose(static_cast<Resources*>(p)->bytes,a.cel,a.image_slots);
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
    return res;
}

#ifdef AT1_RECIPE_MODE5
#include "at1/effect_mode5_recipe.hpp"
#include "effect_mode5_recipe_cpu.inc"
#endif

static void cpu_test() {
    Snapshot input;
    auto res=resources();
    auto src=source(res);
    auto read=[&]{return recipe::read_mode17(input.effect,input.actor);};
    auto in=read();
    assert(in && in->count==3 && in->actor.image_slots[0]==11);
    using Blend = model::Material::Blend;
    const auto high=recipe::SourceMaterial{{255,64,0,255},3,255}.resolve();
    assert(high && (*high==model::Material{{255/128.f,0.5f,0,1},Blend::additive}));
    auto plan=recipe::plan_mode17(*in,true);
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
    auto group=recipe::compile_mode17(*in,src);
    assert(group && group->surfaces.size()==4 && group->passes.size()==10 && group->images.size()==1);
    for (const auto [start,n]: {std::pair{0u,1u},std::pair{4u,2u},std::pair{7u,3u}}) {
        assert(std::get<model::Clear>(group->passes[start]).target==n);
        const auto &p=std::get<model::HseDraw>(group->passes[start+1]);
        assert(p.target==n && p.pose.duration==10 && p.transform.origin.y16==2144*16);
        assert(p.material==model::Material{});
        const auto &w=std::get<model::SurfaceDraw>(group->passes[start+2]);
        assert(w.source==n && w.target==0 && w.sprites.size()==(n==2 ? 128 : 32));
        assert((w.material==model::Material{{17/128.f,127/128.f,0,(n==1 ? 80 : n==2 ? 83 : 40)/128.f},
            n==2 ? Blend::source_over : Blend::additive}));
        assert(w.sprites[0].vertices[0].u16==8 && w.sprites[0].vertices[0].v16==8);
        assert(w.sprites[0].vertices[1].u16==4104 && w.sprites[0].vertices[1].v16==24);
        assert(w.scissor && w.scissor->left==31);
    }
    auto unsupported=*in;
    unsupported.blend=2;
    assert(!recipe::compile_mode17(unsupported,src));
    auto moved=src;
    (*moved.projection)[3][0]+=20.f;
    auto shifted=recipe::compile_mode17(*in,moved);
    assert(shifted && std::get<model::SurfaceDraw>(shifted->passes[2]).sprites[0].vertices[0].x16==
        std::get<model::SurfaceDraw>(group->passes[2]).sprites[0].vertices[0].x16+20*16);
    moved.projection.reset();
    assert(!recipe::compile_mode17(*in,moved));
    res.atlas->indices.clear();
    assert(!recipe::compile_mode17(*in,src));
    put(input.effect,256,std::uint64_t{0x7500}); // bit 13 forces 128; bit 12 suppresses wrappers
    put(input.effect,44,std::int8_t{0});
    in=read(); plan=recipe::plan_mode17(*in,true);
    assert(plan->reset_first_wave && plan->dispatcher_bracket && plan->publish_middle_alpha==128);
    assert(!plan->leading.paint && !plan->trailing.paint && plan->middle.waves[0].phase==0 && plan->middle.waves[0].amplitude==0);
    put(input.effect,44,std::int8_t{-1});
    in=read(); plan=recipe::plan_mode17(*in,true);
    assert(!plan->reset_first_wave && plan->middle.waves[0].phase==17 && plan->middle.waves[0].amplitude==7);
    plan=recipe::plan_mode17(*in,false);
    assert(plan->middle.paint && plan->middle.waves.empty());
    put(input.actor,119,std::uint8_t{0}); put(input.effect,256,std::uint64_t{0x500});
    in=read(); plan=recipe::plan_mode17(*in,true);
    assert(plan->publish_middle_alpha && *plan->publish_middle_alpha==0 && !plan->middle.paint);
    put(input.effect,44,std::int8_t{9}); assert(!read());
    put(input.effect,44,std::int8_t{8}); assert(read());
    put(input.effect,20,5u); assert(!read());
}

#ifdef AT1_RECIPE_RETAIL
#ifdef AT1_RECIPE_CONTINUATION
#ifdef AT1_RECIPE_MODE5
#include "effect_mode5_continuation_cpu.inc"
#else
#include "effect_continuation_cpu.inc"
#endif
#endif
static void retail_test(const char *elf, [[maybe_unused]] const char *artifacts) {
    using namespace ps2;
    // Populate data segments exactly as in the existing trace witness.
    std::ifstream file(elf,std::ios::binary);
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)),{});
    const auto read=[&]<class T>(unsigned at) {
        T word{}; std::memcpy(&word,bytes.data()+at,sizeof(T)); return word;
    };
    const auto offset=read.operator()<std::uint32_t>(28);
    const auto size=read.operator()<std::uint16_t>(42), count=read.operator()<std::uint16_t>(44);
    for (unsigned i=0;i<count;++i) {
        const auto at=offset+i*size;
        if (read.operator()<std::uint32_t>(at)!=1) continue;
        std::memcpy(g_ram+read.operator()<std::uint32_t>(at+8),bytes.data()+read.operator()<std::uint32_t>(at+4),
                    read.operator()<std::uint32_t>(at+16));
    }
    constexpr unsigned owner=0x18000, actor=0x13000, gp=0x40000, sp=0x1000000;
    constexpr unsigned table=0x14000, start=0x15000, parts=0x16000, buffer=0x20000;
    auto res=resources();
    auto src=source(res);
    std::memcpy(g_ram+start,res.bytes.data(),res.bytes.size());
    st8(table,3); st32(table+4,start+12); st32(table+12,table+32); st32(table+16,parts);
    for (unsigned i=0;i<3;++i) { st8(table+32+i,1); st32(parts+4*i,start+48+28*i); }
    gen::typed=true;
#ifdef AT1_RECIPE_CONTINUATION
#ifdef AT1_RECIPE_MODE5
    mode5_continuation_test(res,src,artifacts);
#else
    continuation_test(*src.projection,artifacts);
#endif
#elif defined(AT1_RECIPE_MODE5)
    mode5_retail_test(res,src);
#else
    for (unsigned flags: {0x500u,0x700u,0x2700u,0x1700u,0xf00u,0x100u,0x4500u}) {
        for (const auto n: {std::int8_t{-1},std::int8_t{0},std::int8_t{3}}) {
            Snapshot input;
            put(input.effect,44,n); put(input.effect,256,std::uint64_t{0x1000000000000017}|flags);
            if (flags==0x4500) put(input.actor,119,std::uint8_t{0});
            (*src.projection)[3][0]= flags==0x2700 ? 1000.f : 2048.f;
            std::memcpy(g_ram+owner,input.effect.data(),input.effect.size());
            std::memcpy(g_ram+actor,input.actor.data(),input.actor.size());
            auto state=recipe::read_mode17(input.effect,input.actor);
            const auto plan=recipe::plan_mode17(*state,src.scene_output);
            auto compiled=recipe::compile_mode17(*state,src);
            assert(compiled && ld32(owner+88)==17 && ld8(owner+256)==0x17);
            st32(gen::queue,buffer); st32(gen::queue+48,0);
            st32(0xd01850,gen::queue);
            st8(gp-26616,1); st8(gp-26615,flags&0x200 ? 1 : 0);
            st16(gp-26614,256); st16(gp-26612,256); st8(gp-26610,8); st8(gp-26609,8);
            st16(gp-26608,1); st16(gp-26606,31); st16(gp-26604,19); st16(gp-26602,610); st16(gp-26600,411);
            Cpu c{}; c.budget=1000000;
            std::memcpy(c.vu0.vf+20,&*src.projection,sizeof(*src.projection));
            c.vu0.vf[0].w[3]=std::bit_cast<std::uint32_t>(1.f);
            set32(c.r[16],owner); set32(c.r[29],sp); set32(c.r[28],gp);
            struct Output { Resources *resources; std::optional<model::Group> group; } observed{&res,{}};
            {
                at1_effect_author::ScopedCapture witness({&observed,
                    [](void *p,std::uint16_t ordinal) noexcept -> std::shared_ptr<const hse::IndexedImage> {
                        assert(ordinal==11); return static_cast<Output*>(p)->resources->atlas;
                    },
                    [](void *p,model::Group &&group) noexcept { static_cast<Output*>(p)->group=std::move(group); }});
                gen::unit_001F(c,196,0); // retail slot for L_0017F23C (mode 17)
                assert(c.pc==0x17f270 && c.r[29].w[0]==sp);
            }
            assert(ld32(owner+88)==(plan->reset_first_wave ? 0u : 17u));
            assert(ld32(owner+56)==(plan->reset_first_wave ? 0u : 7u));
            assert(ld64(owner+256)==((state->flags&~0xffULL)|static_cast<unsigned>(plan->publish_middle_alpha.value_or(0x17))));
            if (compiled->passes.empty()) { assert(!observed.group); continue; }
            assert(observed.group && observed.group->passes.size()==compiled->passes.size() && ld32(gen::queue)>buffer);
            for (unsigned i=0;i<compiled->passes.size();++i) {
                const auto &x=compiled->passes[i], &y=observed.group->passes[i];
                assert(x.index()==y.index());
                if (const auto *a=std::get_if<model::Clear>(&x)) {
                    assert(a->target==std::get<model::Clear>(y).target);
                } else if (const auto *p=std::get_if<model::HseDraw>(&x)) {
                    const auto &q=std::get<model::HseDraw>(y);
                    assert(p->target==q.target && p->pose.duration==q.pose.duration && p->material==q.material);
                    assert(p->transform.origin.y16==q.transform.origin.y16 && p->transform.y_scale==q.transform.y_scale);
                } else {
                    const auto &a=std::get<model::SurfaceDraw>(x), &b=std::get<model::SurfaceDraw>(y);
                    assert(a.source==b.source && a.material==b.material);
                    assert(a.scissor && b.scissor && a.scissor->top==b.scissor->top);
                    assert(a.wave->phase_degrees==b.wave->phase_degrees && a.wave->amplitude==b.wave->amplitude);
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
        }
    }
#endif
}
#endif

int main(int argc,char **argv) {
    cpu_test();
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
