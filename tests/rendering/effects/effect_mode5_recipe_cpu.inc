// Mode 5 source witness. The HSE/TIM bytes are controlled valid format inputs;
// the dispatch, actor rewriting, wave builders and projector are retail AOT.
// This is differential source coverage, not a captured campaign scene.
#ifdef AT1_MODE5_VULKAN
void at1_mode5_vulkan_compare(const model::Group &retail, const model::Group &native);
#endif
#ifdef AT1_RECIPE_RETAIL
#include "at1_effect_recipe_binding.hpp"
#endif

static Snapshot mode5_snapshot() {
    Snapshot input;
    put(input.effect,20,5u);
    put(input.effect,36,7u);
    put(input.effect,45,std::uint8_t{48});
    put(input.effect,46,std::uint8_t{0});
    put(input.effect,47,std::uint8_t{40});
    put(input.effect,188,std::uint8_t{96});
    put(input.effect,189,std::uint8_t{24});
    put(input.effect,190,std::uint8_t{112});
    put(input.actor,12,std::int16_t{0});
    put(input.actor,14,std::int16_t{0});
    for (unsigned i=0;i<3;++i) {
        put(input.effect,120+4*i,1.f);put(input.effect,152+4*i,1.f);
        put(input.effect,88+4*i,400+200*static_cast<int>(i));
        put(input.effect,56+4*i,24+8*static_cast<int>(i));
    }
    return input;
}

static std::array<std::uint8_t,66080> mode5_tim(Resources &res) {
    // Large overlapping cels make alpha/order errors visible in readback,
    // not merely distinct in a command list of disjoint tiny sprites.
    for (unsigned i=0;i<3;++i) {
        put(res.bytes,48+28*i+12,std::uint16_t{64});
        put(res.bytes,48+28*i+14,std::uint16_t{64});
    }
    std::array<std::uint8_t,66080> tim{};
    constexpr std::array<std::uint8_t,20> header{16,0,0,0,9,0,0,0,12,2,0,0,0,0,0,0,0,1,1,0};
    constexpr std::array<std::uint8_t,12> image{12,0,1,0,0,0,0,0,128,0,0,1};
    std::copy(header.begin(),header.end(),tim.begin());
    std::copy(image.begin(),image.end(),tim.begin()+532);
    put(tim,20+2*7,std::uint16_t{0x801f});
    put(tim,20+2*8,std::uint16_t{0x03e0});
    put(tim,20+2*9,std::uint16_t{0xfc00});
    for (unsigned y=0;y<256;++y) for (unsigned x=0;x<256;++x)
        tim[544+y*256+x]=static_cast<std::uint8_t>(7+(x/2+y/3)%3);
    auto decoded=hse::tim8(tim);
    assert(decoded && decoded->palette[7]==0x801f && decoded->indices.size()==65536);
    res.atlas=std::make_shared<hse::IndexedImage>(std::move(*decoded));
    return tim;
}

static void mode5_cpu_test() {
    auto input=mode5_snapshot();
    auto res=resources(); mode5_tim(res);
    auto src=source(res);
    auto in=recipe::read_mode5(input.effect,input.actor);
    assert(in && in->count==3 && in->actor.image_slots[0]==11);
    auto plan=recipe::plan_mode5(*in,true);
    assert(plan);
    auto group=recipe::Compiler::compile(*in,src);
    assert(group && group->images.size()==1);
    unsigned waves=0,sprites=0,projected=0;
    const auto &paint=std::get<model::HseDraw>(group->passes[1]);
    assert(paint.material==model::Material{});
    for (const auto &pass:group->passes) {
        if (const auto *draw=std::get_if<model::SurfaceDraw>(&pass)) {
            assert(draw->target==0 && draw->source==paint.target);
            projected+=draw->resident ? unsigned(std::max(1.f,draw->resident->wave[3])) : draw->sprites.size();
            if (draw->wave) { ++waves; assert(draw->wave->axis==at1::effect_wave::Axis::vertical_bands); }
            else ++sprites;
        }
    }
    assert(waves==4 && sprites==2);
    assert(projected>sprites && "wave bands are resident instances, not CPU-projected vertices");
    auto missing=src; missing.projection.reset();
    assert(!recipe::Compiler::compile(*in,missing));
    auto invalid=*in; invalid.actor.material.rgba[3]=128;
    assert(!recipe::Compiler::compile(invalid,src)); // direct projected HSE requires the live matrix
    auto direct=src;
    direct.hse_projection=recipe::Source::HseProjection{*src.projection,true};
    const auto direct_group=recipe::Compiler::compile(invalid,direct);
    assert(direct_group && std::ranges::any_of(direct_group->passes,
        [](const auto &pass){return std::holds_alternative<model::ImageQuad>(pass);}));
    invalid=*in; invalid.flags|=std::uint64_t{1}<<13;
    assert(!recipe::Compiler::compile(invalid,src));
    invalid=*in; invalid.layers[0].alpha=65;
    assert(!recipe::Compiler::compile(invalid,src)); // doubled alpha exceeds native material
    invalid=*in; invalid.actor.flags&=~32u;
    assert(!recipe::Compiler::compile(invalid,src));
    res.atlas.reset();
    assert(!recipe::Compiler::compile(*in,src));
    put(input.effect,20,17u);
    assert(!recipe::read_mode5(input.effect,input.actor));
}

#ifdef AT1_RECIPE_RETAIL
static void mode5_compare(const model::Group &native,const model::Group &retail) {
    assert(native.surfaces.front().clip==retail.surfaces.front().clip && native.images.size()==retail.images.size());
    for (unsigned i=0;i<native.images.size();++i) {
        assert(native.images[i].ordinal==retail.images[i].ordinal);
        const auto &a=std::get<model::Image::Indexed>(native.images[i].pixels);
        const auto &b=std::get<model::Image::Indexed>(retail.images[i].pixels);
        assert(a && b && a->palette==b->palette && a->indices==b->indices);
    }
    const auto &clear=std::get<model::Clear>(native.passes[0]);
    const auto *paint=std::get_if<model::HseDraw>(&native.passes[1]);
    auto cursor=native.passes.begin()+2;
    unsigned source_id{};
    for (const auto &b:retail.passes) {
        if (const auto *other=std::get_if<model::Clear>(&b)) {
            source_id=other->target;
            assert(clear.rgba==other->rgba && native.surfaces[clear.target].clip==retail.surfaces[source_id].clip);
        } else if (const auto *expected=std::get_if<model::HseDraw>(&b)) {
            assert(paint);
            const auto &other=*expected;
            assert(paint->depth==other.depth && paint->material==other.material);
            assert(paint->color_mask==other.color_mask && paint->projection.has_value()==other.projection.has_value());
            assert(paint->transform.origin.x16==other.transform.origin.x16 && paint->transform.origin.y16==other.transform.origin.y16);
            assert(paint->transform.x_scale==other.transform.x_scale && paint->transform.y_scale==other.transform.y_scale);
            assert(paint->transform.rotation==other.transform.rotation && paint->transform.flip_x==other.transform.flip_x && paint->transform.flip_y==other.transform.flip_y);
            assert(paint->pose->cel_count==other.pose->cel_count && paint->pose->group==other.pose->group && paint->pose->duration==other.pose->duration);
            assert(paint->pose->x==other.pose->x && paint->pose->y==other.pose->y && paint->pose->parts.size()==other.pose->parts.size());
            for (unsigned j=0;j<paint->pose->parts.size();++j) {
                const auto &u=paint->pose->parts[j], &v=other.pose->parts[j];
                assert(u.offset==v.offset && u.flags==v.flags && u.size_flags==v.size_flags);
                assert(u.image==v.image && u.u==v.u && u.v==v.v && u.width==v.width && u.height==v.height);
                assert(u.rotation==v.rotation && u.x==v.x && u.y==v.y && u.x_scale==v.x_scale && u.y_scale==v.y_scale);
            }
        } else if (const auto *expected=std::get_if<model::ImageQuad>(&b)) {
            assert(cursor!=native.passes.end());
            const auto &draw=std::get<model::ImageQuad>(*cursor++);
            assert(draw.source && draw.target==expected->target && draw.image==expected->image &&
                   draw.material==expected->material && draw.scissor==expected->scissor);
            const auto &local=*draw.source;
            if (expected->source) {
                assert(local.x==expected->source->x && local.y==expected->source->y && local.uv16==expected->source->uv16);
                assert(source_matrix(local)==source_matrix(*expected->source));
                continue;
            }
            const unsigned count=local.rectangle ? 2 : 4;
            std::array<at1::effect_projection::FloatCorner,4> corners{};
            std::uint32_t status{};
            const auto evaluate=[&](const auto &axis,unsigned corner) {
                const auto word=[](float x){return std::bit_cast<std::uint32_t>(x);};
                return std::bit_cast<float>(ps2::fp::ee::add(status,
                    ps2::fp::ee::add(status,word(axis[0]),word(corner&1 ? axis[1] : -axis[1])),
                    word(corner&2 ? axis[2] : -axis[2])));
            };
            for (unsigned i=0;i<count;++i) {
                const unsigned corner=local.rectangle && i==1 ? 3 : i;
                corners[i]={evaluate(local.x,corner),evaluate(local.y,corner),0};
            }
            auto projector=at1::effect_projection::Projector::prepare({32,source_matrix(local)});
            assert(projector);
            const auto projected=projector->project_hse(corners,count);
            assert(projected && !projected->culled);
            for (unsigned i=0;i<4;++i) {
                const auto &p=projected->corners[i];
                const auto &q=expected->vertices[i];
                assert(p.x16==q.x16 && p.y16==q.y16 && p.z==q.z);
                assert(local.uv16[(i&1) ? 2 : 0]==q.u16 && local.uv16[(i&2) ? 3 : 1]==q.v16);
            }
        } else {
            assert(cursor!=native.passes.end());
            const auto draw=expanded_surface(std::get<model::SurfaceDraw>(*cursor++)),other=expanded_surface(std::get<model::SurfaceDraw>(b));
            assert(draw.source==clear.target && other.source==source_id && draw.target==other.target &&
                   draw.material==other.material && draw.scissor==other.scissor);
            assert(draw.wave.has_value()==other.wave.has_value() && draw.sprites.size()==other.sprites.size() && draw.quads.size()==other.quads.size());
            assert(draw.quads.empty());
            if (draw.wave) {
                const auto &u=*draw.wave,&v=*other.wave;
                assert(u.axis==v.axis && u.phase_degrees==v.phase_degrees && u.half_period==v.half_period && u.amplitude==v.amplitude);
                assert(u.x==v.x && u.y==v.y && u.z==v.z && u.x_scale==v.x_scale && u.y_scale==v.y_scale && u.projected==v.projected);
            }
            for (unsigned j=0;j<draw.sprites.size();++j) {
                assert(draw.sprites[j].culled==other.sprites[j].culled);
                for (unsigned k=0;k<2;++k) {
                    const auto &u=draw.sprites[j].vertices[k],&v=other.sprites[j].vertices[k];
                    if (u.u16!=v.u16 || u.v16!=v.v16) {
                        std::fprintf(stderr,"mode5 UV sprite=%u corner=%u native=%d,%d retail=%d,%d\n",j,k,u.u16,u.v16,v.u16,v.v16);
                        std::abort();
                    }
                    if (!draw.sprites[j].culled) assert(u.x16==v.x16 && u.y16==v.y16 && u.z==v.z);
                }
            }
        }
    }
    assert(cursor==native.passes.end());
}

static void mode5_retail_test(Resources &res,recipe::Source src) {
    using namespace ps2;
    // Half-layout vertical bands are substantially wider than mode 17's
    // horizontal fixture; keep packet output clear of gp-relative globals.
    constexpr unsigned owner=0x18000,actor=0x13000,gp=0x40000,sp=0x1000000,buffer=0x200000;
    const auto tim=mode5_tim(res);
    namespace binding=at1_effect_recipe_binding;
    namespace assets=at1_native_effect_assets;
    assets::Session session;
    assert(session.acquire(assets::ImageId{11},tim));
    // The same relocated ownership that 0x12ae30 publishes, consumed by
    // both the original HSE reader and the production pre-author binding.
    constexpr unsigned table=0x14000,start=0x15000,arena=0x17000,allocations=0x19000,registry=0xc265e0;
    std::memcpy(g_ram+start,res.bytes.data(),res.bytes.size());
    st16(registry,2);st32(registry+4,table);st32(registry+8,arena);st32(registry+12,allocations);st16(registry+16,1);
    st32(allocations,start);st8(table+8,3);st32(table+12,arena+516);st32(table+16,arena+4);
    for (unsigned i=0;i<3;++i) { st8(arena+516+i,1);st32(arena+4+4*i,start+48+28*i); }
    st32(0xc26520,128);st32(0xc26524,128);st32(0xc26528,1);
    unsigned admitted=0,refused=0;
    for (unsigned flags:{0x100u,0x500u,0x700u,0x1500u,0x1700u})
      for (auto count:{std::int8_t{-1},std::int8_t{0},std::int8_t{1},std::int8_t{3}})
      for (std::uint8_t alpha:{83,128}) {
        auto input=mode5_snapshot();
        put(input.actor,119,alpha);
        src.hse_projection=recipe::Source::HseProjection{*src.projection,true};
        put(input.effect,44,count);
        put(input.effect,256,std::uint64_t{0x1000000000000017}|flags);
        std::memcpy(g_ram+owner,input.effect.data(),input.effect.size());
        std::memcpy(g_ram+actor,input.actor.data(),input.actor.size());
        auto state=recipe::read_mode5(input.effect,input.actor);
        assert(state);
        const auto before=std::vector<std::uint8_t>(g_ram+owner,g_ram+owner+264);
        auto compiled=recipe::Compiler::compile(*state,src);
        assert(std::memcmp(before.data(),g_ram+owner,before.size())==0);
        st32(gen::queue,buffer);st32(gen::queue+48,0);st32(0xd01850,gen::queue);
        st8(gp-26616,1);st8(gp-26615,flags&0x200 ? 1 : 0);
        st16(gp-26614,256);st16(gp-26612,256);st8(gp-26610,8);st8(gp-26609,8);
        st16(gp-26608,1);st16(gp-26606,31);st16(gp-26604,19);st16(gp-26602,610);st16(gp-26600,411);
        Cpu c{};c.budget=1000000;
        std::memcpy(c.vu0.vf+20,&*src.projection,sizeof(*src.projection));
        c.vu0.vf[0].w[3]=std::bit_cast<std::uint32_t>(1.f);
        set32(c.r[4],owner);set32(c.r[16],owner);set32(c.r[29],sp);set32(c.r[28],gp);
        st64(sp+8,0x1db8e8);
        bind_source_camera(c,src,owner);
        st32(0xd01850+1156,1);
        const auto memory_before_bind=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
        auto bound=binding::bind_mode5(c,{src.scene,src.scissor},session);
        assert(std::memcmp(memory_before_bind.data(),g_ram,kRamSize)==0);
        assert(bound.value.has_value()==compiled.has_value());
        if (bound.value) {
            assert(bound.refusal==binding::Refusal::none);
            if (!compiled->passes.empty()) mode5_compare(*compiled,bound.value->group);
            compiled=std::move(bound.value->group);
        }
        struct Output { Resources *resources; std::optional<model::Group> group; } observed{&res,{}};
        {
            at1_effect_author::ScopedCapture capture({&observed,
                [](void *p,std::uint16_t ordinal) noexcept -> std::shared_ptr<const hse::IndexedImage> {
                    assert(ordinal==11);return static_cast<Output*>(p)->resources->atlas;
                },
                [](void *p,model::Group &&group) noexcept { static_cast<Output*>(p)->group=std::move(group); }});
            namespace cut=ps2::at1_effect_graph_cut;
            auto receipt=std::make_shared<at1_authored_effect_ingress::Receipt>(1,1,1);
            receipt->complete(at1_authored_effect_ingress::Admission::staged);
            cut::Scoped retained(c,{1,0,receipt},true,cut::Author::mode5);
            assert(cut::pending());
            // Execute the unmodified reference writers while checking whether
            // the production continuation would consume the same direct draw.
            gen::unit_001F(c,188,0);
            assert(c.pc==0x17f270 && c.r[29].w[0]==sp);
            cut::finish(c,cut::Author::mode5);
            assert(!cut::pending());
        }
        assert(std::memcmp(g_ram+actor,input.actor.data(),input.actor.size())==0);
        assert(ld32(owner+88)==400 && ld32(owner+56)==24);
        assert(ld64(owner+256)==((state->flags&~0xffULL)|((flags&0x400) ? unsigned(alpha) : 0x17u)));
        if (!compiled) { ++refused;continue; }
        ++admitted;
        if (compiled->passes.empty()) { assert(!observed.group);continue; }
        assert(observed.group && ld32(gen::queue)>buffer);
        mode5_compare(*compiled,*observed.group);
#ifdef AT1_MODE5_VULKAN
        if (count==3 && (flags==0x500 || flags==0x700)) at1_mode5_vulkan_compare(*observed.group,*compiled);
#endif
      }
    assert(admitted==40 && refused==0);
    std::printf("mode5 retail recipe: admitted=%u refused=%u\n",admitted,refused);
}
#endif
