// Distinct source descriptors deliberately share one texture and one mesh.
// Expected color and D32 come from the input layers, never pooled descriptors
// or the generated indirect argument buffer.
namespace pc_batching_test {
using namespace pc_material_test;

constexpr std::array<unsigned,4> atlas{
    0x2031579bu,0x40953b61u,0x606d8327u,0x402971b5u};

unsigned fog_color(unsigned ordinal) {
    return (17u+ordinal*29u)%256u |
        ((43u+ordinal*47u)%256u)<<8 |
        ((91u+ordinal*67u)%256u)<<16;
}

unsigned fogged(unsigned rgba,unsigned fog) {
    unsigned result=rgba&0xff000000u;
    // The authored halfway fog is integer 128/256 with the complementary
    // 127/256 contribution. All four source vertices have that same value.
    for(unsigned channel=0;channel<3;++channel) {
        const auto color=(rgba>>(channel*8))&255u;
        const auto haze=(fog>>(channel*8))&255u;
        result|=((128u*color+127u*haze)/256u)<<(channel*8);
    }
    return result;
}

Recipe shared_recipe(unsigned format,unsigned resource,std::uint64_t image) {
    Layer layer;layer.x=0;layer.y=0;layer.w=16;layer.h=12;layer.z=100;
    layer.blend=Blend::over;layer.image=image;layer.texels=atlas;
    layer.alpha_test=true;layer.reference=33;
    auto result=recipe(layer,format,resource);
    auto mesh=std::make_shared<scene_source::WorldGeometry>(*result.source.geometry);
    for(auto &vertex:std::span(mesh->vertices).first(mesh->count))vertex.fog=128;
    result.source.geometry=std::move(mesh);
    result.source.prim|=32u;result.state.prim=result.source.prim;
    return result;
}

Layer describe(Recipe &item,unsigned ordinal,unsigned compare,
        const std::array<unsigned,4> &texels=atlas) {
    const unsigned column=ordinal&1u,row=(ordinal>>1)&1u;
    const auto fog=fog_color(ordinal);
    auto &state=item.state.ctx[0];
    // Region clamp pins each axis to the selected texel. The sampler, source
    // image and pipeline stay compatible while the material words differ.
    state.clamp=2u|(2u<<2)|(std::uint64_t(column)<<4)|(std::uint64_t(column)<<14)|
        (std::uint64_t(row)<<24)|(std::uint64_t(row)<<34);
    item.state.fogcol=fog;
    const unsigned reference=33u+ordinal%62u;
    state.test=(1u<<16)|(std::uint64_t(compare)<<17)|1u|(5u<<1)|(reference<<4);
    auto expected=item.layer;
    expected.x+=item.source.model[3][0];expected.y+=item.source.model[3][1];
    expected.z+=item.source.model[3][2];expected.compare=compare;
    expected.reference=reference;expected.texels.fill(fogged(texels[row*2+column],fog));
    return expected;
}

void descriptor_batch(bool counted,unsigned format) {
    initialize(format);
    need(g_gpu.world_indirect,"material descriptor fixture needs indirect firstInstance");
    g_gpu.world_indirect_count=counted;
    auto base=shared_recipe(format,0x7101,at1_tim2_transfer::kNativeSourceBit|0x50434d7101ull);
    constexpr unsigned instances=1100;
    std::vector<Layer> expected;
    expected.reserve(instances+4);
    for(unsigned i=0;i<instances;++i) {
        auto item=base;item.source.instance=0x7200+i;
        const float x=i%37==0 ? 2000.f : float(4+(i%5)*8);
        const float y=float(4+((i/5)%3)*12),z=float((i%3)*8);
        item.source.model[3]={x,y,z,1};
        expected.push_back(describe(item,i,2));
        queue(item);
    }
    // The same locations and exact depths distinguish first-writer wins
    // under strict depth from last-writer wins under greater-or-equal.
    for(unsigned i=0;i<4;++i) {
        auto item=base;item.source.instance=0x7400+i;
        item.source.model[3]={12,16,24,1};
        expected.push_back(describe(item,300+i,i<2 ? 3 : 2));
        queue(item);
    }
    world_indirect_calls=world_indirect_capacity=0;
    world_raster_draws=world_passes=world_compute_dispatches=0;
    measure_world=true;
    const auto encoder=encode();
    measure_world=false;
    oracle(read(encoder,SC.gen->color,SC.gen->depth),expected,format,
        "distinct fog/clamp/alpha descriptors with overlapping depth ties",3);
    std::printf("WORLD_MATERIAL_DESCRIPTORS counted=%u format=%u instances=%zu buckets=%u passes=%u dispatches=%u draws=%u\n",
        unsigned(counted),format,expected.size(),world_indirect_calls,world_passes,
        world_compute_dispatches,world_raster_draws);
}

void descriptor_depth(bool counted) {
    initialize(PSMCT32,width,height,0x32u);
    g_gpu.world_indirect_count=counted;
    auto first=shared_recipe(PSMCT32,0x7451,at1_tim2_transfer::kNativeSourceBit|0x50434d7451ull);
    auto mesh=std::make_shared<scene_source::WorldGeometry>(*first.source.geometry);
    for(auto &vertex:std::span(mesh->vertices).first(mesh->count))vertex.local[2]=70000;
    first.source.geometry=std::move(mesh);first.layer.z=70000;
    first.source.model[3]={8,12,0,1};first.state.ctx[0].zbuf=2ull<<24;
    auto second=first;second.source.instance=0x7452;
    second.source.model[3][2]=-4000;second.state.ctx[0].zbuf=1ull<<24;
    auto saturated=describe(first,2,2),full=describe(second,3,2);
    saturated.z=65535; // authored Z16 clamps before the common D32 conversion
    const std::array expected{saturated,full};
    queue(first);queue(second);
    oracle(read(encode(),SC.gen->color,SC.gen->depth),expected,PSMCT32,
        "per-descriptor Z16 saturation followed by Z24 depth",2);
}

void retained_descriptors() {
    initialize(PSMCT32);
    hw::scene_motion_capture(true);
    auto base=shared_recipe(PSMCT32,0x7501,at1_tim2_transfer::kNativeSourceBit|0x50434d7501ull);
    std::vector<Recipe> recipes;
    std::vector<Layer> expected;
    std::vector<std::shared_ptr<const WorldInstance>> left,right;
    for(unsigned i=0;i<12;++i) {
        auto item=base;item.source.instance=0x7600+i;
        item.source.model[3]={float(4+(i%4)*8),float(4+(i/4)*12),float(i%3)*8,1};
        expected.push_back(describe(item,40+i,2));
        left.push_back(queue(item));recipes.push_back(std::move(item));
    }
    oracle(read(encode(),SC.gen->color,SC.gen->depth),expected,PSMCT32,
        "original distinct material descriptors",3);
    for(auto &item:recipes) {
        item.source.frame=2;
        auto &camera=item.source.source.camera;
        camera.sample=2;camera.eye={-8,0,0,1};
        camera.view=scene_camera::view_from_pose(camera.axes,camera.eye,camera.bias_zoom);
        right.push_back(queue(item));
    }
    oracle(read(encode(),SC.gen->color,SC.gen->depth),expected,PSMCT32,
        "next original distinct material descriptors",3,8);

    auto staging=make_gen(width,height,width,height);
    LOp opening{};opening.picture_layout=0x504342;
    opening.motion_clear=std::array<std::uint8_t,4>{
        background&255u,(background>>8)&255u,(background>>16)&255u,background>>24};
    motion_begin_native(*staging,opening);
    auto &frame=*staging->motion->native;frame.picture=1;frame.trace=true;
    for(const auto &node:left) {
        frame.world_nodes.emplace(OrderedSceneFrame::WorldKey{
            node->source.object.lifetime,node->source.object.instance},node);
        frame.actions.emplace_back(node);
    }
    auto next=frame;next.identity=std::make_shared<const unsigned>(0);next.picture=2;
    next.actions.clear();next.world_nodes.clear();
    for(const auto &node:right) {
        next.world_nodes.emplace(OrderedSceneFrame::WorldKey{
            node->source.object.lifetime,node->source.object.instance},node);
        next.actions.emplace_back(node);
    }
    const auto output=::at1::wgpu_scene::HeldSceneTarget::retain({0x504342,width,height},0x504342,
        staging->color,staging->depth,0xffffffu);
    need(bool(output),"retain multi-material motion target");
    const auto sample=[&](::at1::scene_motion::Sample phase,float shift) {
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        need(frame.prepare_pair(next,encoder),"prepare multi-material camera pair");
        need(frame.record_sample(next,phase,encoder,*output),"sample retained multi-material pair");
        oracle(read(encoder,output->color(),output->depth()),expected,PSMCT32,
            "retained descriptor motion",3,shift);
    };
    const auto preparation=at1HalBeginEncoding(g_device,nullptr);
    need(frame.prepare_pair(next,preparation),"prepare retained roster before optional recording");
    submit(preparation);
    const auto cancelled=at1HalBeginEncoding(g_device,nullptr);
    need(frame.record_sample(next,{1,2},cancelled,*output),"record discarded material roster");
    at1HalEncoderRelease(cancelled);
    // Keep an earlier roster reservation alive while another phase records
    // and submits. Each result must still use its own camera offsets.
    const auto delayed=at1HalBeginEncoding(g_device,nullptr);
    need(frame.record_sample(next,{1,4},delayed,*output),"record delayed material roster");
    sample({3,4},6);
    oracle(read(delayed,output->color(),output->depth()),expected,PSMCT32,
        "delayed retained descriptor motion",3,2);
    sample({1,4},2);sample({1,2},4);

    // Later source-only publications reuse the authored identities with
    // new descriptors and texels. The held pair still owns its inputs.
    hw::scene_motion_capture(false);
    const std::array<unsigned,4> replacement{0x204c1b35u,0x405e6327u,0x60712955u,0x403d6b43u};
    auto image=base.layer;image.texels=replacement;publish(image);
    std::vector<std::shared_ptr<const WorldInstance>> pressure;
    for(unsigned i=0;i<1100;++i) {
        auto item=base;item.source.instance=0x10000+i;item.source.frame=3;
        item.source.model[3][0]=2000;
        // Independent source cameras retire the sampled camera page as
        // well as rolling the material/pose arenas. All pressure stays offscreen.
        auto &camera=item.source.source.camera;
        camera.sample=3;camera.eye={-float(i),0,0,1};
        camera.view=scene_camera::view_from_pose(camera.axes,camera.eye,camera.bias_zoom);
        describe(item,1000+i,2,replacement);pressure.push_back(queue(item));
    }
    std::vector<Layer> changed;
    for(unsigned i=0;i<recipes.size();++i) {
        auto &item=recipes[i];item.source.frame=3;item.source.source.camera.sample=3;
        changed.push_back(describe(item,80+i,2,replacement));queue(item);
    }
    oracle(read(encode(),SC.gen->color,SC.gen->depth),changed,PSMCT32,
        "later source descriptors and image revision",3,8);
    gpu::retire_images(base.layer.image);
    hw::scene_world_retire_range(unsigned(base.source.resource),1);
    sample({3,4},6);sample({1,4},2);sample({1,2},4);
    std::puts("PASS retained material descriptors: source/quarter/half/three-quarter preserve independent RGBA/D32 after image and owner replacement.");
}

void dispatch_paths() {
    const bool available=g_gpu.world_indirect,counted=g_gpu.world_indirect_count;
    need(available,"dispatch comparison needs indirect firstInstance");
    std::array<Pixels,2> direct;
    for(unsigned route=0;route<3;++route) for(unsigned fragmented=0;fragmented<2;++fragmented) {
        initialize(PSMCT32);
        g_gpu.world_indirect=route!=0;
        g_gpu.world_indirect_min_batch=route==2 ? 1u : 2u;
        auto base=shared_recipe(PSMCT32,0x7a01,at1_tim2_transfer::kNativeSourceBit|0x50434d7a01ull);
        std::vector<Layer> expected;
        // Alternating strict/non-strict depth deliberately produces singleton
        // buckets. Both recipes include distinct descriptor offsets, overlaps,
        // nonzero pooled geometry/pose offsets and an offscreen object.
        for(unsigned i=0;i<19;++i) {
            auto item=base;item.source.instance=0x7a00+i;
            item.source.model[3]={i==7 ? 2000.f : float(4+(i%5)*8),
                float(4+((i/5)%3)*12),float((i%3)*8),1};
            expected.push_back(describe(item,40+i,fragmented ? 2+(i&1u) : 2));
            queue(item);
        }
        world_indirect_calls=world_indirect_capacity=0;
        world_raster_draws=world_passes=world_compute_dispatches=0;
        measure_world=true;
        const auto encoder=encode();
        measure_world=false;
        auto actual=read(encoder,SC.gen->color,SC.gen->depth);
        oracle(actual,expected,PSMCT32,"direct and generated descriptor addressing",3);
        if(!route) direct[fragmented]=actual;
        else need(actual.color==direct[fragmented].color && actual.depth==direct[fragmented].depth,
            "direct, adaptive and always-indirect preserve identical color/depth");
        std::printf("WORLD_DISPATCH route=%s grouping=%s instances=%zu buckets=%u candidates=%u passes=%u dispatches=%u draws=%u\n",
            route==0 ? "direct" : route==1 ? "adaptive" : "indirect",fragmented ? "fragmented" : "coherent",
            expected.size(),world_indirect_calls,world_indirect_capacity,world_passes,world_compute_dispatches,world_raster_draws);
    }
    // The same whole-page direct bindings survive descriptor rollover and
    // later image publication in a retained camera pair.
    g_gpu.world_indirect=false;
    retained_descriptors();
    g_gpu.world_indirect=available;g_gpu.world_indirect_count=counted;g_gpu.world_indirect_min_batch=2;
    retained_descriptors();
    std::puts("PASS direct/indirect source and retained descriptor paths preserve independent RGBA/D32.");
}

void pixels() {
    const bool counted=g_gpu.world_indirect_count;
    for(unsigned format:{PSMCT24,PSMCT32}) {
        descriptor_batch(false,format);
        if(counted)descriptor_batch(true,format);
    }
    descriptor_depth(false);
    if(counted)descriptor_depth(true);
    retained_descriptors();
    dispatch_paths();
    std::puts("PASS compatible material batches preserve fog, region clamp, alpha references, strict depth ties and source order.");
}
} // namespace pc_batching_test
