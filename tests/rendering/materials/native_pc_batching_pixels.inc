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
    auto expected=translated(item.layer,item.source.model[3]);
    expected.compare=compare;
    expected.reference=reference;expected.texels.fill(fogged(texels[row*2+column],fog));
    return expected;
}

void descriptor_batch(unsigned format) {
    initialize(format);
    auto base=shared_recipe(format,0x7101,at1_tim2_transfer::kNativeSourceBit|0x50434d7101ull);
    constexpr unsigned instances=1100;
    std::vector<Layer> expected;
    expected.reserve(instances+4);
    for(unsigned i=0;i<instances;++i) {
        auto item=base;item.source.instance=0x7200+i;
        const float x=i%37==0 ? offscreen_x : float(4+(i%5)*8);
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
    world_indirect_calls=0;
    measure_world=true;
    const auto encoder=encode();
    measure_world=false;
    const auto visible=std::ranges::count_if(expected,[](const Layer &layer) {return layer.x<width;});
    need(world_indirect_calls && world_indirect_calls<visible,
        "distinct source material descriptors share indirect calls when bindings match");
    oracle(read(encoder,SC.gen->color,SC.gen->depth),expected,format,
        "distinct fog/clamp/alpha descriptors with overlapping depth ties",3);
}

void descriptor_depth() {
    initialize(PSMCT32,width,height,PSMZ16);
    auto first=shared_recipe(PSMCT32,0x7451,at1_tim2_transfer::kNativeSourceBit|0x50434d7451ull);
    auto mesh=std::make_shared<scene_source::WorldGeometry>(*first.source.geometry);
    for(auto &vertex:std::span(mesh->vertices).first(mesh->count))vertex.local[2]=70000;
    first.source.geometry=std::move(mesh);first.layer.z=70000;
    first.source.model[3]={8,12,0,1};first.state.ctx[0].zbuf=std::uint64_t(PSMZ16&15u)<<24;
    auto second=first;second.source.instance=0x7452;
    second.source.model[3][2]=-4000;second.state.ctx[0].zbuf=std::uint64_t(PSMZ24&15u)<<24;
    auto saturated=describe(first,2,2),full=describe(second,3,2);
    saturated.z=(1u<<16)-1u; // authored Z16 clamps before the common D32 conversion
    const std::array expected{saturated,full};
    queue(first);queue(second);
    oracle(read(encode(),SC.gen->color,SC.gen->depth),expected,PSMCT32,
        "per-descriptor Z16 saturation followed by Z24 depth",2);
}

void retained_descriptors() {
    initialize(PSMCT32);
    hw::scene_motion_capture(true);
    constexpr unsigned picture_layout=0x504342;
    constexpr int camera_shift=8;
    auto base=shared_recipe(PSMCT32,0x7501,at1_tim2_transfer::kNativeSourceBit|0x50434d7501ull);
    std::vector<Recipe> recipes;
    std::vector<Layer> expected;
    start_world_capture(picture_layout);
    for (unsigned i=0;i<12;++i) {
        auto item=base;item.source.instance=0x7600+i;
        item.source.model[3]={float(4+(i%4)*8),float(4+(i/4)*12),float(i%3)*8,1};
        expected.push_back(describe(item,40+i,2));
        queue(item);recipes.push_back(std::move(item));
    }
    oracle(read(encode(),SC.gen->color,SC.gen->depth),expected,PSMCT32,
        "original distinct material descriptors",3);
    const auto left=take_world_capture(base.source.frame);

    start_world_capture(picture_layout);
    for (auto &item:recipes) {
        ++item.source.frame;
        auto &camera=item.source.source.camera;
        ++camera.sample;camera.eye={float(-camera_shift),0,0,1};
        camera.view=scene_camera::view_from_pose(camera.axes,camera.eye,camera.bias_zoom);
        queue(item);
    }
    oracle(read(encode(),SC.gen->color,SC.gen->depth),expected,PSMCT32,
        "next original distinct material descriptors",3,camera_shift);
    const auto right=take_world_capture(recipes.front().source.frame);
    const auto staging=make_gen(width,height,width,height);
    const auto output=::at1::wgpu_scene::HeldSceneTarget::retain({picture_layout,width,height},picture_layout,
        staging->color,staging->depth,0xffffffu);
    need(bool(output),"retain multi-material motion target");
    const auto sample=[&](::at1::scene_motion::Sample phase) {
        const auto shift=float(camera_shift)*float(phase.offset_ns)/float(phase.span_ns);
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        need(left->prepare_pair(*right,encoder),"prepare multi-material camera pair");
        need(left->record_sample(*right,phase,encoder,*output),"sample retained multi-material pair");
        oracle(read(encoder,output->color(),output->depth()),expected,PSMCT32,
            "retained descriptor motion",3,shift);
    };
    sample({1,4});sample({1,2});

    // Later source-only publications reuse the authored identities with
    // new descriptors and texels. The held pair still owns its inputs.
    hw::scene_motion_capture(false);
    const std::array<unsigned,4> replacement{0x204c1b35u,0x405e6327u,0x60712955u,0x403d6b43u};
    auto image=base.layer;image.texels=replacement;publish(image);
    std::vector<std::shared_ptr<const WorldInstance>> pressure;
    for(unsigned i=0;i<1100;++i) {
        auto item=base;item.source.instance=0x10000+i;item.source.frame=3;
        item.source.model[3][0]=offscreen_x;
        describe(item,1000+i,2,replacement);pressure.push_back(queue(item));
    }
    std::vector<Layer> changed;
    for(unsigned i=0;i<recipes.size();++i) {
        auto &item=recipes[i];item.source.frame=3;item.source.source.camera.sample=3;
        changed.push_back(describe(item,80+i,2,replacement));queue(item);
    }
    oracle(read(encode(),SC.gen->color,SC.gen->depth),changed,PSMCT32,
        "later source descriptors and image revision",3,camera_shift);
    gpu::retire_images(base.layer.image);
    hw::scene_world_retire_range(unsigned(base.source.resource),1);
    sample({3,4});sample({1,4});sample({1,2});
    std::puts("PASS retained material descriptors: source/quarter/half/three-quarter preserve independent RGBA/D32 after image and owner replacement.");
}

void pixels() {
    for (unsigned format:{PSMCT24,PSMCT32}) descriptor_batch(format);
    descriptor_depth();
    retained_descriptors();
    std::puts("PASS compatible material batches preserve fog, region clamp, alpha references, strict depth ties and source order.");
}
} // namespace pc_batching_test
