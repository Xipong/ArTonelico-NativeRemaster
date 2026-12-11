// Resource activations are sampled independently of the republished instance.
static void physical_world_operands() {
    using namespace live;
    auto geometry=std::make_shared<scene_source::WorldGeometry>();
    auto mesh=std::make_shared<WorldMesh>();
    mesh->source=geometry;
    auto node=std::make_shared<WorldInstance>();
    node->mesh=mesh;
    node->source.object.geometry=geometry;
    node->material=std::make_shared<WorldMaterial>();
    node->texture=std::make_shared<DecodedTexture>();
    Gen target;
    target.w=64;target.h=48;target.logical_w=64;target.logical_h=48;
    OwnedScene::WorldPose pose;
    const auto operand=[&](const OwnedScene::World &world,std::int64_t time) {
        return physical_world_operand(pose,world,target,time,[](const auto &,const auto &){return false;});
    };
    const OwnedScene::World first(node);
    const auto original=operand(first,1);
    need(bool(original),"ordinary immutable World has comparable physical inputs");
    // Published World operands are immutable. The FIFO only recycles an
    // instance after all readers release it and resets its preparation then.
    const auto publish=[&](const WorldInstance &prior,auto edit) {
        auto next=std::make_shared<WorldInstance>(prior);
        edit(*next);
        return OwnedScene::World{std::move(next)};
    };
    const auto identical=publish(*node,[](auto &){});
    need(operand(identical,2)==original,"republished World preserves the same physical inputs");
    const auto moved=publish(*identical.object,[](auto &value){value.source.object.model[3][0]=9;});
    const auto camera=publish(*identical.object,[](auto &value){value.source.object.source.camera.view[0][3]=4;});
    need(operand(moved,2)!=original && operand(identical,2)==original,"a different sampled pose repaints World");
    need(operand(camera,2)!=original && operand(first,2)==original,"a new camera repaints World");
    auto current=publish(*node,[](auto &value){value.texture=std::make_shared<DecodedTexture>();});
    current.resources=std::make_shared<OwnedScene::WorldResourceEvent>(OwnedScene::WorldResourceEvent{
        current.object,4,std::make_shared<OwnedScene::WorldResourceEvent>(OwnedScene::WorldResourceEvent{node,0,{}})});
    need(operand(current,3)==original && operand(current,4)!=original,
        "a decoded texture revision takes effect at its own publication time");
    const auto rigid=publish(*current.object,[](auto &value){
        value.source.object.program=std::make_shared<scene_source::WorldModelState>();
    });
    const auto first_program=operand(rigid,4);
    need(first_program && first_program->program,"a rigid model binds its actual shader constants");
    const auto same=physical_world_operand(pose,rigid,target,4,[](const auto &...){return false;},&*first_program);
    need(same==first_program,"equal sampled model constants reuse their physical operand");
    const auto recolored=publish(*rigid.object,[](auto &value){
        auto model=std::make_shared<scene_source::WorldModelState>(*value.source.object.program);
        model->color[1]=0.5f;value.source.object.program=std::move(model);
    });
    const auto changed=physical_world_operand(pose,recolored,target,4,[](const auto &...){return false;},&*first_program);
    need(changed && changed!=first_program,"a recolored model invalidates the previous prefix");
    const auto live_uv=publish(*recolored.object,[](auto &value){
        auto model=std::make_shared<scene_source::WorldModelState>(*value.source.object.program);
        model->uv=std::make_shared<scene_source::WorldUvValue>();value.source.object.program=std::move(model);
    });
    need(!operand(live_uv,4),"a live UV source must be sampled by the ordinary renderer");
    const auto live_pose=publish(*recolored.object,[](auto &value){
        value.source.object.visual_updates=std::make_shared<scene_source::VisualWorldChannel>();
    });
    need(!operand(live_pose,4),"a live same-timestamp pose cannot certify a frozen raster prefix");
    current.lifetime=std::make_shared<OwnedScene::WorldLifetime>(1,0,8);
    need(!operand(current,8),"World retirement forbids a stale prefix operand");
    current.lifetime=std::make_shared<OwnedScene::WorldLifetime>(1,0);
    auto second_node=current;
    ps2::visual_state::SceneSampler sampler;
    {
        ps2::visual_state::SceneSampleScope frame(&sampler);
        need(current.visible(8),"first World member is live at the sampled time");
        current.lifetime->retire(8,true);
        need(second_node.visible(8),"one recording observes the same membership at both nodes");
    }
    {
        ps2::visual_state::SceneSampleScope next_frame(&sampler);
        need(second_node.visible(7) && !second_node.visible(8),
             "the next recording observes the exact World retirement boundary");
    }
}

// Exercise the real sealed roster and sampler, including an atlas change
// that needs no new GPU mesh or material. All parts switch on the seal,
// not at their separate EE writer timestamps.
static void hse_chart_events() {
    using namespace live;
    auto saved_roster=std::move(LV.visual_roster);
    auto saved_canvas=std::move(LV.canvas_roster);
    const auto saved_chart=LV.visual_roster_chart;
    const auto saved_revision=LV.visual_roster_revision;
    const auto saved_closed=std::exchange(LV.closed_roster_revision,0);
    const auto saved_end=std::exchange(LV.visual_roster_end,std::nullopt);
    LV.visual_roster.clear();LV.canvas_roster.clear();LV.visual_roster_chart={};LV.visual_roster_revision=0;
    const auto part=[](std::uint64_t instance,std::uint64_t revision,float x,float u,std::uint8_t alpha) {
        auto value=std::make_shared<WorldInstance>();
        value->source.object.instance=instance;value->source.object.lifetime=1;
        value->source.object.actor_local_revision=revision;
        value->source.object.birth_time={1,0};
        value->source.object.model[3][0]=x;
        value->source.object.uv_transform={8,4,u,0};
        value->source.object.actor_opacity=alpha;
        return value;
    };
    auto old_head=part(1,1,10,3,128),old_body=part(2,2,20,13,64);
    auto new_head=part(1,3,-10,55,96),new_body=part(2,4,-20,65,128);
    auto new_extra=part(3,5,-30,75,128);
    auto mesh=std::make_shared<WorldMesh>();
    auto material=std::make_shared<WorldMaterial>();
    for(auto &node:{old_head,old_body,new_head,new_body,new_extra}) {
        node->mesh=mesh;node->material=material;
    }
    OwnedScene first;first.continuity=1;
    first.actions.emplace_back(OwnedScene::World(old_head));
    first.actions.emplace_back(OwnedScene::World(old_body));
    first.publish_events(100);
    OwnedScene second;second.continuity=1;
    second.actions.emplace_back(OwnedScene::World(new_head));
    second.actions.emplace_back(OwnedScene::World(new_body));
    second.actions.emplace_back(OwnedScene::World(new_extra));
    second.publish_events(200);
    OwnedScene::WorldPose pose;
    for(unsigned i=0;i<2;++i) {
        const auto &world=std::get<OwnedScene::World>(second.actions[i]);
        const auto &old=i ? old_body : old_head;
        const auto &next=i ? new_body : new_head;
        for(auto time:{100,150,199,200,201}) {
            const auto &selected=world.resource_at(time);
            const auto sample=OwnedScene::sample_world(pose,world,selected,time);
            const auto &expected=(time<200 ? old : next)->source.object;
            need(&selected==(time<200 ? old : next).get() &&
                 sample.pose.model==expected.model && sample.pose.uv_transform==expected.uv_transform &&
                 sample.author.actor_opacity==expected.actor_opacity,
                 "HSE source seal must select one compatible local chart, including atlas coordinates and opacity");
        }
    }
    const auto &extra=std::get<OwnedScene::World>(second.actions[2]);
    need(!extra.visible(199) && extra.visible(200),"new HSE part cannot appear before its sealed roster");
    OwnedScene third;third.continuity=1;
    third.actions.emplace_back(OwnedScene::World(new_head));
    third.actions.emplace_back(OwnedScene::World(new_body));
    third.publish_events(300);
    auto returned=part(3,6,40,85,96);returned->mesh=mesh;returned->material=material;
    OwnedScene fourth;fourth.continuity=1;
    fourth.actions.emplace_back(OwnedScene::World(new_head));
    fourth.actions.emplace_back(OwnedScene::World(new_body));
    fourth.actions.emplace_back(OwnedScene::World(returned));
    fourth.publish_events(400);
    const auto &reappeared=std::get<OwnedScene::World>(fourth.actions[2]);
    need(reappeared.visible(250) && !reappeared.visible(300) &&
         !reappeared.visible(399) && reappeared.visible(400),
         "rapid omission and reappearance must preserve both visibility intervals");
    for(auto time:{250,400}) {
        const auto &selected=reappeared.resource_at(time);
        const auto sample=OwnedScene::sample_world(pose,reappeared,selected,time);
        const auto &expected=(time==250 ? new_extra : returned)->source.object;
        need(sample.pose.model==expected.model && sample.pose.uv_transform==expected.uv_transform &&
             sample.author.actor_opacity==expected.actor_opacity,"reappeared part must use the chart of its visible interval");
    }

    LV.visual_roster.clear();LV.canvas_roster.clear();LV.visual_roster_chart={};LV.visual_roster_revision=0;
    // A matched part keeps the same material/UV, and the next chart
    // explicitly names its predecessor. The exact resource event is
    // unchanged even though the compatible local transform approaches it.
    auto matched_old=part(11,10,0,3,128),matched_next=part(11,11,8,3,128);
    auto changed_old=part(12,12,0,3,128),changed_next=part(12,13,8,4,128);
    auto ambiguous_old=part(13,14,0,3,128),ambiguous_next=part(13,15,8,3,128);
    for(auto &node:{matched_old,matched_next,changed_old,changed_next,ambiguous_old,ambiguous_next}) {
        node->mesh=mesh;node->material=material;
    }
    matched_next->source.object.actor_previous_revision=10;
    changed_next->source.object.actor_previous_revision=12; // renderer must still refuse changed UV
    // No correspondence witness for the ambiguous pair.
    OwnedScene bridge_left;bridge_left.continuity=1;
    for(const auto &node:{matched_old,changed_old,ambiguous_old})bridge_left.actions.emplace_back(OwnedScene::World(node));
    bridge_left.publish_events(1000);
    OwnedScene bridge_right;bridge_right.continuity=1;
    for(const auto &node:{matched_next,changed_next,ambiguous_next})bridge_right.actions.emplace_back(OwnedScene::World(node));
    bridge_right.publish_events(2000);
    const auto sample_bridge=[&](unsigned index,std::int64_t time,bool smooth,
                                 visual_state::SceneHistory history=visual_state::SceneHistory::visual) {
        visual_state::SceneSampleScope scope(nullptr,false,{}, {},time,history,smooth);
        const auto &world=std::get<OwnedScene::World>(bridge_right.actions[index]);
        const auto &selected=world.resource_at(time);
        const auto sample=OwnedScene::sample_world(pose,world,selected,time);
        return sample.pose.model[3][0];
    };
    for(unsigned phase=0;phase<=8;++phase) {
        const auto time=1000+125*phase;
        need(sample_bridge(0,time,true)==float(phase),"compatible HSE cel translation stepped");
        need(sample_bridge(0,time,false)==(phase==8 ? 8.f : 0.f),"disabled transition changed original cel");
        need(sample_bridge(0,time,true,visual_state::SceneHistory::authored)==(phase==8 ? 8.f : 0.f),
             "physical HSE sample used visual bridge");
        need(sample_bridge(1,time,true)==(phase==8 ? 8.f : 0.f),"changed atlas blended despite refusal");
        need(sample_bridge(2,time,true)==(phase==8 ? 8.f : 0.f),"unwitnessed part blended despite refusal");
    }
    // Exercise decoded indexed art through the real resource-event and
    // Vulkan atlas admission path, without requiring the private game ELF.
    auto pixels=std::make_shared<native_image::ImagePixels>();
    pixels->revision=90101;pixels->packed.resize(64*64);
    for(unsigned y=1;y<5;++y)for(unsigned x=1;x<5;++x)
        pixels->packed[(2+y)*64+2+x]=x<3 ? 1 : 2;
    for(unsigned y=5;y<11;++y)for(unsigned x=5;x<9;++x)
        pixels->packed[(2+y)*64+20+x]=x<7 ? 1 : 2;
    auto image=std::make_shared<native_image::Image>();
    image->id=90102;image->revision=90101;image->width=image->height=64;
    image->format=0x13;image->pixels=pixels;
    auto palette=std::make_shared<native_image::Palette>();
    palette->id=90103;palette->revision=90104;
    palette->valid.set();
    palette->entries[1]=0x800000ffu;palette->entries[2]=0x80ff0000u;
    auto atlas_source=std::make_shared<native_image::Texture>();
    atlas_source->width=atlas_source->height=64;atlas_source->levels=1;
    atlas_source->images[0]=image;atlas_source->palette=palette;
    auto atlas_material=std::make_shared<WorldMaterial>();
    atlas_material->native_image=atlas_source;
    auto &setup=atlas_material->setup;
    setup[0]=2u|8u|16u|64u|512u|2048u|8192u|16384u;
    setup[3]=1;setup[7]=5u|(1u<<4)|(2u<<8)|(1u<<14)|(1u<<18)|(1u<<24)|(1u<<26);
    setup[8]=64;setup[14]=0x13;setup[15]=6u|(6u<<8);
    atlas_material->authored=pc_material::decode(setup.data());
    need(qmap_alpha_support::zero_opacity_is_inert(atlas_material->authored),"morph fixture has a safe alpha material");
    const auto morph_pair=[&](unsigned instance,std::int64_t start) {
        auto a=part(instance,1,0,2,128),b=part(instance,2,8,20,128);
        for(auto &node:{a,b}) {
            node->mesh=mesh;node->material=atlas_material;node->source.native_image=atlas_source;
            node->source.object.uv_transform[0]=node->source.object.uv_transform[1]=12;
            node->source.object.uv_transform[3]=2;
        }
        b->source.object.actor_previous_revision=1;
        OwnedScene left;left.continuity=1;
        left.actions.emplace_back(OwnedScene::World(a));left.publish_events(start,true);
        OwnedScene right;right.continuity=1;
        right.actions.emplace_back(OwnedScene::World(b));right.publish_events(start+1000,true);
        // Publishing retains recently retired actors at their original draw
        // ordinals. Select the live owner; the first action can belong to a
        // previous transition and legitimately have no generated cells.
        const auto found=std::ranges::find_if(right.actions,[&](const auto &action) {
            const auto *world=std::get_if<OwnedScene::World>(&action);
            return world && world->authored && world->object->source.object.instance==instance;
        });
        need(found!=right.actions.end(),"published HSE transition retains its authored owner");
        return std::get<OwnedScene::World>(*found);
    };
    const auto reconstructed=morph_pair(101,3000);
    need(reconstructed.resources && reconstructed.resources->morph,"adjacent art prepared three texture phases");
    const auto &frames=*reconstructed.resources->morph;
    need(frames[0]->texture && frames[0]->texture->texture &&
         frames[0]->texture==frames[1]->texture && frames[1]->texture==frames[2]->texture,
         "three generated cells share a real uploaded Vulkan atlas");
    const std::array<std::array<float,2>,3> origin{{{1,1},{15,1},{1,15}}};
    for(unsigned phase=0;phase<=4;++phase) {
        const auto time=3000+250*phase;
        visual_state::SceneSampleScope smooth(nullptr,false,{}, {},time,visual_state::SceneHistory::visual,true);
        const auto &chosen=reconstructed.resource_at(time);
        if(phase==0 || phase==4) {
            need(!chosen.visual_morph_id && chosen.source.object.uv_transform[2]==(phase==4 ? 20.f : 2.f),
                 "morph retains exact authored endpoint");
        } else {
            need(&chosen==frames[phase-1].get(),"intermediate source time selects the generated cell");
            const auto sample=OwnedScene::sample_world(pose,reconstructed,chosen,time);
            need(sample.pose.model[3][0]==2.f*phase &&
                 sample.pose.uv_transform[2]==origin[phase-1][0] &&
                 sample.pose.uv_transform[3]==origin[phase-1][1],"morph chart and placement sampled together");
            {
                visual_state::SceneSampleScope authored(nullptr,true,{}, {},time,visual_state::SceneHistory::authored);
                need(!reconstructed.resource_at(time).visual_morph_id,"nested authored read must bypass experimental art");
            }
        }
    }
    const auto repeated=morph_pair(102,5000);
    need(repeated.resources && repeated.resources->morph &&
         (*repeated.resources->morph)[0]->texture==frames[0]->texture,
         "repeat cel transition reuses the already uploaded atlas");
    unsigned attempt=0;
    for(const auto failure:{HseAtlasFailure::allocate,HseAtlasFailure::upload}) {
        LV.hse_morph_atlases.clear();
        const auto start=7000+4000*attempt;
        hse_atlas_failure=failure;
        const auto refused=morph_pair(103+2*attempt,start);
        need(hse_atlas_failure==HseAtlasFailure::none && refused.resources && !refused.resources->morph,
             "failed generated atlas preserves the authored transition");
        need(LV.hse_morph_atlases.empty(),"temporary atlas failure must not become a permanent art refusal");
        const auto retried=morph_pair(104+2*attempt,start+2000);
        need(retried.resources && retried.resources->morph,
             "the same cel pair retries after texture allocation or upload recovers");
        visual_state::SceneSampleScope smooth(nullptr,false,{}, {},start+500,visual_state::SceneHistory::visual,true);
        need(&refused.resource_at(start+500)==refused.resources->previous->value.get(),
             "retry preserves the original selected cel in an older publication");
        ++attempt;
    }
    need(atlas_source->images[0]->pixels==pixels && pixels->packed[(2+1)*64+2+1]==1,
         "synthesis never modifies source pixels");
    LV.visual_roster.clear();LV.canvas_roster.clear();LV.visual_roster_chart={};LV.visual_roster_revision=0;
    auto guest=std::make_shared<WorldInstance>(*new_head);
    guest->source.object.actor_local_revision=0;
    auto label=std::make_shared<HeldCanvasInk>();
    label->content_key=17;
    const auto field=[&](std::int64_t time) {
        OwnedScene scene;scene.continuity=1;
        scene.actions.emplace_back(OwnedScene::World(guest));
        scene.actions.emplace_back(OwnedScene::Canvas{label,{0,0,1,1},{at1::native_ui::VisualProducer::menu_label,9,1},{}});
        scene.publish_events(time);
        return scene;
    };
    const auto before=field(500);
    scene_close_visual_roster(550);
    scene_close_visual_roster(575);
    const auto after=field(600);
    const auto &old_world=std::get<OwnedScene::World>(before.actions[0]);
    const auto &returning=std::get<OwnedScene::World>(after.actions[0]);
    need(old_world.visible(549) && !old_world.visible(550) && returning.visible(549) &&
         !returning.visible(550) && !returning.visible(599) && returning.visible(600),
         "a complete physical source ends the roster and a returning guest owner starts at the new publication");
    need(before.roster_revision==LV.closed_roster_revision && after.roster_revision>LV.closed_roster_revision,
         "resuming the roster does not make an older sealed bank continuous");
    const auto &old_canvas=std::get<OwnedScene::Canvas>(before.actions[1]);
    const auto &new_canvas=std::get<OwnedScene::Canvas>(after.actions[1]);
    need(old_canvas.sample(549) && new_canvas.sample(549) && !new_canvas.sample(550) &&
         !new_canvas.sample(599) && new_canvas.sample(600),
         "Canvas history retains its earlier sample and the physical gap");
    LV.visual_roster=std::move(saved_roster);LV.canvas_roster=std::move(saved_canvas);
    LV.visual_roster_chart=saved_chart;LV.visual_roster_revision=saved_revision;
    LV.closed_roster_revision=saved_closed;
    LV.visual_roster_end=saved_end;
}

// Check the immutable inputs retained by two adjacent Screen paints. In this
// material CT24 masks alpha, depth is read-only and texel RGB ignores vertex alpha.
static void retained_source_over_sprites() {
    using namespace live;
    OwnedScene scene;
    auto texture=std::make_shared<DecodedTexture>();
    texture->alpha=pc_material::AlphaRange::constant(128);
    OwnedScene::RasterSetup setup{};
    setup[0]=2u|8u|16u|32u|512u|2048u|8192u;
    setup[3]=PSMCT24;setup[7]=0x44100;
    OwnedScene::Draw draw{};
    draw.texture=texture;draw.destination=true;
    draw.run.look.native_compose=draw.run.look.ct24_sprite=true;
    draw.run.look.mask=7;draw.run.shapes=1;draw.run.vertices=6;
    std::array<Vtx,6> vertices{};
    const auto paint=[&](unsigned alpha) {
        for(auto &v:vertices)v.a=float(alpha);
        scene.hold_draw(draw,setup.data(),vertices);
    };
    paint(0);
    need(scene.actions.empty(),"zero source-over leaves the original CT24 bytes in place");
    paint(128);paint(47);paint(207);
    need(scene.actions.size()==1 && scene.held_setups[0][51]==2 &&
        !std::get<OwnedScene::Draw>(scene.actions[0]).destination,"same RGB never needs a second blend");
    vertices[0].s+=0.5f;paint(47);
    need(scene.actions.size()==2 && std::get<OwnedScene::Draw>(scene.actions.back()).destination,
        "different texel coordinates retain fractional source-over");
    texture=std::make_shared<DecodedTexture>();
    texture->alpha={0,128,true};draw.texture=texture;paint(128);paint(47);
    need(scene.actions.size()==4 && scene.held_setups.back()[51]==0,"mixed texel alpha retains the destination");
    const auto &third=std::get<OwnedScene::Draw>(scene.actions[2]);
    const auto &fourth=std::get<OwnedScene::Draw>(scene.actions[3]);
    need(third.setup_index==fourth.setup_index && scene.held_setups.size()==2,
         "retained draws share the same effective raster setup");
    ++setup.back();vertices[0].si=0xc0000000u;paint(67);
    const auto &changed=std::get<OwnedScene::Draw>(scene.actions.back());
    need(changed.setup_index==2 && scene.setup_for(changed).back()==setup.back() &&
         scene.held_vertices[changed.run.first_vertex].si==(0xc0000000u|changed.setup_index),
         "a changed setup keeps its new index and both vertex flags");

}

static void retained_sprite_damage_pixels() {
    using namespace live;
    namespace visual=::at1::vulkan_scene;
    constexpr unsigned width=64,height=32;
    auto ink=make_sampled_texture(g_device,At1VkTextureFormat_RGBA8Unorm,1,1,1);
    const unsigned texel=0x80808080;
    const At1VkRgba8MipData mip{&texel,1};
    need(at1VkUploadRgba8MipChain(g_device,ink->texture,1,&mip),"upload immutable sprite texel");
    ink->alpha=pc_material::AlphaRange::constant(128);
    constexpr std::uint64_t layout=1;
    const auto make_scene=[&](int x,std::shared_ptr<DecodedTexture> cutout={},
                              std::shared_ptr<DecodedTexture> front={},bool zero_depth=false,bool cursor=true) {
        auto scene=std::make_shared<OwnedScene>();
        scene->device=g_device;scene->continuity=1;scene->projection=1.f;scene->layout_generation=layout;
        scene->width=scene->logical_w=width;scene->height=scene->logical_h=height;
        scene->clear={8,16,36,90};
        const auto sprite=[&](float x,float y,float w,float h,float red,float alpha,bool masked=false,
                              std::shared_ptr<DecodedTexture> texture={}) {
            OwnedScene::Draw draw{};
            draw.texture=texture ? texture : masked ? cutout : ink;draw.destination=true;
            draw.run.look.native_compose=draw.run.look.blend=true;
            draw.run.look.ct24_sprite=!zero_depth;
            draw.run.look.zwrite=zero_depth;
            draw.run.look.mask=7;draw.run.shapes=1;draw.run.vertices=6;
            draw.run.scissor[2]=width;draw.run.scissor[3]=height;
            OwnedScene::RasterSetup setup{};
            setup[0]=2u|8u|16u|32u|512u|2048u|8192u;setup[3]=PSMCT24;
            setup[7]=0x44100;setup[41]=4;
            if(zero_depth){setup[0]&=~32u;setup[23]=0xffffu;}
            if(masked){setup[15]=1;setup[42]=1u<<16;}
            const auto vertex=[&](float xx,float yy){
                const float u=masked ? 32.f*(xx-x)/w : 8.f;
                return Vtx{xx,yy,0,red,128,48,alpha,u,8,1,0,0};
            };
            const std::array vertices{vertex(x,y),vertex(x+w,y),vertex(x,y+h),
                                      vertex(x+w,y),vertex(x+w,y+h),vertex(x,y+h)};
            scene->hold_draw(draw,setup.data(),vertices);
        };
        sprite(1,1,62,30,10,128);
        if (cursor)sprite(float(x),8,8,8,250,128);
        sprite(12,6,11,11,0,64);
        if(cutout)sprite(32,5,12,8,220,128,true);
        if(front)sprite(5.25f,4.75f,22,15,180,128,false,front);
        return scene;
    };
    auto planes=make_gen(width,height,width,height);
    const auto target=visual::VisualTarget::retain({layout,width,height},1,planes->color,planes->depth,0xffffffu);
    const auto read_planes=[&](At1VkEncoder enc,At1VkTexture color,At1VkTexture exact,At1VkTexture depth) {
        vulkan_test::Readback buffer(g_device,3*width*height*4);
        copy_planes(enc,buffer.get(),std::array{color,exact,depth},width,height,2);
        return buffer;
    };
    const auto paint=[&](const OwnedScene &scene,const OwnedScene *previous,bool ordered=true,std::int64_t time=1) {
        measured_sprite_target=target->color();
        sprite_color_copies=sprite_passes=0;
        sprite_clear_area.fill(~0u);
        auto enc=at1VkBeginEncoding(g_device);
        need(previous ? scene.record_over(*previous,time,enc,*target) : scene.record_at(time,enc,*target),
            "record sprite stack");
        measured_sprite_target=nullptr;
        if (ordered && hw::g_gpu.local_color_pl) {
            need(sprite_color_copies==0 && sprite_passes==1,
                "opaque, masked and blended sprites share the attachment clear and one ordered color pass");
            Look over;
            over.native_compose=over.ct24_sprite=over.blend=true;over.mask=7;
            need(hw::g_gpu.pipelines.contains(hw::pipe_key(over,false,true)),
                 "retained sprite stack selects the ordered attachment pipeline");
        }
        const auto buffer=read_planes(enc,target->color(),LV.replay_scratch.planes->depth_owner->integer,target->depth());
        const auto commands=at1VkEncoderFinish(enc);
        const auto producing=commands ? at1VkSubmit(g_device,1,&commands) : 0;
        need(producing,"submit sprite stack and readback");
        scene.recording_submitted(*target);
        at1VkCommandBufferRelease(commands);at1VkEncoderRelease(enc);hw::scene_submitted();
        std::array<unsigned,3*width*height> pixels;
        need(buffer.read(sizeof pixels,pixels.data(),producing),"read all sprite stack pixels");
        return pixels;
    };
    {
        OwnedScene screen;
        screen.device=g_device;screen.continuity=1;screen.projection=1;
        screen.width=screen.logical_w=width;screen.height=screen.logical_h=height;
        screen.clear={83,75,49,167};
        const auto layer=[&](std::array<unsigned,4> texels,unsigned alpha) {
            auto texture=make_sampled_texture(g_device,At1VkTextureFormat_RGBA8Unorm,4,1,1);
            const At1VkRgba8MipData mip{texels.data(),texels.size()};
            need(at1VkUploadRgba8MipChain(g_device,texture->texture,1,&mip),"upload independent strip image");
            texture->alpha=pc_material::AlphaRange::constant(128);
            OwnedScene::Draw draw{};
            draw.texture=texture;draw.destination=true;
            auto &run=draw.run;run.look.native_compose=run.look.ct24_sprite=run.look.blend=true;
            run.look.mask=7;run.shapes=1;run.vertices=6;
            run.scissor[2]=width;run.scissor[3]=height;
            OwnedScene::RasterSetup setup{};
            setup[0]=2u|8u|16u|32u|512u|2048u|8192u;setup[3]=PSMCT24;setup[7]=0x44100;
            setup[15]=2;setup[41]=4;setup[42]=3u<<16;
            const auto vertex=[&](float x,float y) {
                return Vtx{x,y,0,71,249,128,float(alpha),64.f-64.f*x/width,8,1,0,0};
            };
            const std::array v{vertex(2,3),vertex(width-2,3),vertex(2,height-3),
                vertex(width-2,3),vertex(width-2,height-3),vertex(2,height-3)};
            screen.hold_draw(draw,setup.data(),v);
        };
        layer({0x80ccff10,0x801b080a,0x802ab83d,0x80ffd300},128);
        layer({0x800c2bf7,0x80f04070,0x800707f8,0x805cb324},171);
        auto &front=std::get<OwnedScene::Draw>(screen.actions.at(1));
        need(front.blends_previous_sprite,"same-chart fractional strip has an opaque predecessor");
        measure_world=true;
        const auto start=world_raster_draws;
        const auto fused=paint(screen,nullptr,false);
        need(world_raster_draws==start+1,"two source images require one raster draw");
        front.blends_previous_sprite=false;
        const auto separate=paint(screen,nullptr,false);
        need(world_raster_draws==start+3 && separate==fused &&
            (fused[width*4+8]>>24)==167 && fused[width*4+8]!=fused[0],
            "paired strips preserve all RGB, alpha and depth samples across the viewport");
        measure_world=false;
    }
    for (bool direct:{false,true}) {
        OwnedScene scene;
        scene.device=g_device;scene.continuity=1;scene.projection=1.f;
        scene.width=scene.logical_w=width;scene.height=scene.logical_h=height;
        scene.clear={210,199,188,87};
        OwnedScene::Draw draw{};
        draw.run.shapes=1;draw.run.vertices=6;draw.run.scissor[2]=width;draw.run.scissor[3]=height;
        draw.run.look.native_compose=draw.run.look.blend=true;
        draw.run.look.direct_color=direct;draw.run.look.mask=7;
        OwnedScene::RasterSetup setup{};
        setup[0]=0xaa28u;setup[3]=PSMCT24;setup[7]=0x44100;setup[51]=1;
        const auto vertex=[](float x,float y){return Vtx{x,y,0,122,82,30,64,0,0,1,0,0};};
        const std::array vertices{vertex(0,0),vertex(width,0),vertex(0,height),
            vertex(width,0),vertex(width,height),vertex(0,height)};
        scene.hold_draw(draw,setup.data(),vertices);
        measure_world=true;
        const auto draws=world_raster_draws;
        const auto result=paint(scene,nullptr,false);
        need(scene.geometry->opening_rgb && world_raster_draws==draws,"opening RGB is written by the attachment clear");
        auto normal=std::make_shared<OwnedScene::Geometry>(*scene.geometry);
        normal->opening_rgb.reset();scene.geometry=normal;
        need(result==paint(scene,nullptr,false) && world_raster_draws==draws+1 &&
            (result.front()>>24)==87,"folded CT24 matches native color arithmetic and keeps original alpha");
        measure_world=false;
    }
    {
        auto screen=make_scene(15);
        const auto reference=paint(*screen,nullptr);
        auto bank=make_gen(width,height,width,height);
        bank->x_scale=screen->projection;
        bank->published_scene=screen;
        bank->defer_visual(screen);
        LOp seal{};
        seal.g=bank.get();seal.picture=1;seal.picture_layout=layout;seal.motion_epoch=LV.motion_epoch;
        const auto enc=at1VkBeginEncoding(g_device);
        const auto publication=[&] {
            publish_visual_scene(seal);
            return take_visual_scene(seal.picture,seal.picture_layout,1);
        };
        const auto deferred=publication();
        need(deferred && !deferred->source_pixels_current,"an unpainted bank needs visual rasterization");
        publish_visual_scene(seal);
        materialize_visual_surface(enc,*bank,true);
        const auto late=take_visual_scene(seal.picture,seal.picture_layout,1);
        need(late && late->source_pixels_current,"a source read after seal supplies the same display");
        const auto still_shown=screen->reuse_recording(*screen,*target,1);
        need(still_shown && late->source_content && still_shown->content==late->source_content,
             "reading the physical bank preserves the independent, identical display paint");
        const auto painted=publication();
        need(painted && painted->source_pixels_current,"an observed Screen presents its immutable source pixels");
        const vulkan_test::Readback buffer(g_device,width*height*4);
        copy_to_buffer(enc,painted->target->color(),buffer.get(),{width,height,1},{0,width*4,height});
        const auto producing=submit_replay(enc,"submit observed Screen source");hw::scene_submitted();
        std::array<unsigned,width*height> physical;
        need(buffer.read(sizeof physical,physical.data(),producing) &&
             std::equal(physical.begin(),physical.end(),reference.begin()),
             "observed Screen source matches independent color and alpha across the whole image");

        need(gpu::prepare_surface_resources(),"prepare the production source sampling descriptor layout");
        gpu::VisualSceneOutput output(g_device,2);
        const auto check_present_route=[&](const VisualPublication &source,bool direct,bool same_bank=true) {
            const auto generation=source.target->generation()+!same_bank;
            output.publish({source.target->color(),source.target,generation},source);
            const auto candidate=!direct && same_bank ? source.source_recording : nullptr;
            const bool bound=same_bank && (direct || candidate);
            need(output.has_source()==bound && output.needs_sample()==bool(source.scene && (!bound || candidate)),
                 "present binds only matching source pixels and retains timed source paint as a reuse candidate");
        };
        check_present_route(*painted,true);
        auto seeded=make_scene(15);
        seeded->continuity=LV.motion_epoch;
        seeded->seed=std::make_shared<OwnedScene::Seed>();
        seeded->seed->color=at1VkTextureAddRef(target->color());
        seeded->seed->known_depth=SeedDepthValue{0,true};
        bank->published_scene=seeded;
        bank->defer_visual(seeded);
        ++seal.picture;
        const auto seeded_encoder=at1VkBeginEncoding(g_device);
        materialize_visual_surface(seeded_encoder,*bank,true);
        const auto seeded_picture=publication();
        need(seeded_picture && seeded_picture->source_pixels_current && !seeded_picture->fixed_sample_ns &&
             seeded_picture->source_recording,
             "a real source read painted the continuous tape with a frozen seed");
        check_present_route(*seeded_picture,false);
        const auto reservation=output.reserve({7,at1VkDeviceGetCompletedSubmissionIndex(g_device)},gpu::make_blit_group);
        need(bool(reservation),"reserve a destination if the source proof does not match the sampled time");
        const auto first=output.sample(*reservation,{7,0},1,true,seeded_encoder,1);
        const auto second=output.sample(*reservation,{7,0},2,true,seeded_encoder,2);
        need(first.source_pixels && first.reused && second.source_pixels && second.reused &&
             first.sample.content==second.sample.content,
             "the verified seed and frozen Screen operands produce the same pixels at both sample times");
        check_present_route(*seeded_picture,false,false);
        submit_replay(seeded_encoder,"submit the seeded source read");hw::scene_submitted();
    }
    {
        auto first=make_scene(8);
        auto second=make_scene(24);
        const auto expected_a=paint(*first,nullptr,false);
        const auto expected_b=paint(*second,nullptr,false);
        need(expected_a!=expected_b,"different cursor positions produce distinguishable reference images");

        auto bank=make_gen(width,height,width,height);
        bank->x_scale=second->projection;
        bank->defer_visual(second);
        auto scene_a=at1VkBeginDeferredEncoding(g_device);
        need(scene_a && at1VkEncoderSealPendingUploads(scene_a),"seal the visual source dependency");
        ::at1::vulkan::UploadStream stream(g_device);
        auto recording=stream.record(scene_a);
        need(first->record_at(1,scene_a,*target),"plan the first image with its own recording uploads");
        const auto buffer_a=read_planes(scene_a,target->color(),LV.replay_scratch.planes->depth_owner->integer,target->depth());
        recording.seal();

        // The native visual command buffer does not exist yet. The FIFO can
        // record a different physical image including its exact depth export.
        const auto fifo=at1VkBeginEncoding(g_device);
        materialize_visual_surface(fifo,*bank,true);
        const auto buffer_b=read_planes(fifo,bank->color,bank->depth_owner->integer,bank->depth);
        need(at1VkEncoderSealPendingUploads(fifo),"seal the second image's source uploads");
        At1VkCommandBuffer commands_a{};
        std::thread visual_recorder([&]{commands_a=at1VkEncoderFinish(scene_a);});
        const auto commands_b=at1VkEncoderFinish(fifo);
        visual_recorder.join();
        const std::array ordered{commands_a,commands_b};
        const auto producing=commands_a && commands_b ? at1VkSubmit(g_device,ordered.size(),ordered.data()) : 0;
        need(producing,
             "submit the delayed visual and independent FIFO encoders in publication order");
        for(auto commands:ordered)at1VkCommandBufferRelease(commands);
        at1VkEncoderRelease(fifo);at1VkEncoderRelease(scene_a);
        std::array<unsigned,3*width*height> actual_a,actual_b;
        need(buffer_a.read(sizeof actual_a,actual_a.data(),producing) &&
             buffer_b.read(sizeof actual_b,actual_b.data(),producing) &&
             actual_a==expected_a && actual_b==expected_b,
             "deferred visual and FIFO recording preserve every RGBA, exact Z and floating Z sample");
    }
    auto hud=make_scene(15,ink);
    hud->actions.erase(hud->actions.begin());
    const auto hud_expected=paint(*hud,nullptr);
    auto mixed=std::make_shared<OwnedScene>(*hud);
    mixed->actions.insert(mixed->actions.begin(),OwnedScene::Canvas{});
    mixed->geometry_current=false;
    need(paint(*mixed,nullptr,false)==hud_expected,"mixed scene preserves opaque and fractional HUD bytes");
    if (hw::g_gpu.local_color_pl) {
        const auto &spans=mixed->geometry->local_sprite_spans;
        need(sprite_passes==2 && sprite_color_copies==0 && spans.size()==1 &&
            spans[0].area.area()<width*height/2,
            "a bounded HUD shares one ordered pass after the scene clear");
    }
    auto first=make_scene(8),next=make_scene(15);
    const auto original=paint(*first,nullptr);
    const auto changed=paint(*next,first.get());
    need(sprite_clear_area==std::array<unsigned,4>{7,7,17,10},"clear only old and new sprite footprints");
    need(next->changed_bounds(*target)==sprite_clear_area,"published damage describes this target's completed paint");
    need(original!=changed && changed==paint(*next,nullptr),"partial and full replay give identical RGBA including overlap");
    auto zfirst=make_scene(8,{},{},true),znext=make_scene(15,{},{},true);
    need(paint(*zfirst,nullptr)==original && paint(*znext,zfirst.get())==changed &&
         sprite_clear_area==std::array<unsigned,4>{7,7,17,10},
         "zero-depth Screen stack updates only the moved footprint and preserves RGBA");

    need(changed[8*width+8]!=original[8*width+8] && changed[9*width+19]!=original[9*width+19],
        "sprite removed and repainted through the unchanged fractional overlay");
    auto hidden=make_scene(15,{},{},false,false);
    const auto background=paint(*hidden,nullptr);
    need(paint(*next,hidden.get())==changed && sprite_clear_area==std::array<unsigned,4>{14,7,10,10},
         "inserting a cursor before a stationary overlay redraws only the cursor footprint");
    need(paint(*hidden,next.get())==background && sprite_clear_area==std::array<unsigned,4>{14,7,10,10},
         "removing a cursor restores the color and depth under the stationary overlay");
    // Moving a depth-writing sprite changes the color a later read sees and
    // whether its Z test passes. Neighboring pixels must retain all three planes.
    const auto feedback=[&](int x) {
        auto scene=make_scene(x,{},{},true);
        unsigned ordinal=0;
        for (auto &action:scene->actions) {
            auto &draw=std::get<OwnedScene::Draw>(action);
            auto &run=draw.run;
            OwnedScene::RasterSetup setup;
            std::ranges::copy(scene->setup_for(draw),setup.begin());
            setup[7]=0x44200;setup[48]=++ordinal==2 ? 91 : 43;setup[51]=0;
            draw.destination=true;
            run.look.ct24_depth_sprite=run.look.direct_color=false;
            run.look.native_compose=run.look.zwrite=run.look.sloped_depth=true;
            run.look.ztest=1;
            draw.setup_index=static_cast<unsigned>(scene->held_setups.size());
            scene->held_setups.push_back(setup);
            for(auto &v:std::span(scene->held_vertices).subspan(run.first_vertex,run.vertices)) v.si=draw.setup_index;
        }
        return scene;
    };
    auto before=feedback(8),after=feedback(15);
    paint(*before,nullptr,false);
    const auto partial=paint(*after,before.get(),false);
    need(sprite_clear_area==std::array<unsigned,4>{7,7,17,10} &&
        partial[width*height+9*width+17]==91 && partial[width*height+9*width+9]==43 &&
        partial[2*width*height+9*width+17]==std::bit_cast<unsigned>(91.f/16777216.f),
        "local framebuffer feedback moves raw and floating Z within the changed footprint");
    need(partial==paint(*after,nullptr,false),"partial feedback matches full RGBA, integer and floating Z");
    scene_reset(true);
    scene_extent(width,height,width,height);
    const auto canvas_state=gpu::state(0,PSMCT32,width,height);
    initialize_fixture_target(canvas_state);
    gpu::wait_idle();
    const auto capture_ink=[&](unsigned x,unsigned y,unsigned object) {
        LOp start{};start.picture_layout=authored_scene::layout.load();
        motion_begin_native(*SC.target().gen,start);
        at1::native_ui::Canvas ink;
        ink.x=x;ink.y=y;ink.width=ink.height=8;
        ink.visual_owner={at1::native_ui::VisualProducer::dialogue,object,0};
        ink.rgba.assign(64,0x4051ca39u);ink.rgba[8]=0;
        need(draw_native_ui(gpu::canvas_target(canvas_state.ctx[0]),ink),"admit fractional CT32 canvas ink");
        gpu::wait_idle();
        auto captured=std::get<OwnedScene::Canvas>(SC.target().gen->motion->native->actions.back());
        captured.events=std::make_shared<OwnedScene::CanvasEvents>(OwnedScene::CanvasEvents{{0,captured.ink,captured.bounds}});
        return captured;
    };
    const auto near=capture_ink(19,12,1),moved=capture_ink(25,12,1),far=capture_ink(52,20,2);
    const auto with_canvas=[&](int x,const OwnedScene::Canvas &caption) {
        auto scene=feedback(x);
        scene->actions.insert(scene->actions.begin()+2,caption); // between the moving sprite and the fractional foreground
        scene->actions.emplace_back(far);
        return scene;
    };
    {
        auto source=with_canvas(15,near);
        source->continuity=LV.motion_epoch;
        // The physical tape has an authored canvas, before the live roster
        // installs its visibility event. Hold the first publication across promotion.
        for (auto &action:source->actions)
            if (auto *canvas=std::get_if<OwnedScene::Canvas>(&action))canvas->events.reset();
        const auto full=paint(*source,nullptr,false,1);
        auto bank=make_gen(width,height,width,height);
        const auto color=color_lease(*bank);
        bank->defer_visual(source);
        bank->requires_visual_scene=true;
        source->source_time_ns=1;
        LOp seal{};
        seal.g=bank.get();seal.picture=81;seal.picture_layout=layout;
        publish_visual_scene(seal);
        const auto fixed=take_visual_scene(seal.picture,layout,1);
        need(fixed && fixed->fixed_sample_ns==1,"receive fixed canvas tape");
        const auto &fixed_scene=static_cast<const OwnedScene &>(*fixed->scene);
        need(fixed_scene.geometry==source->geometry && !fixed_scene.raster_vertices().empty() &&
             fixed_scene.held_vertices.empty() && fixed_scene.held_setups.empty() && fixed_scene.topology.empty(),
             "fixed roster leases frozen Screen geometry without another raster payload");
        ++seal.picture;
        publish_visual_scene(seal);
        const auto repeated=take_visual_scene(seal.picture,layout,1);
        need(repeated && repeated->scene==fixed->scene,"repeated selection retains the same fixed roster");
        // A SceneFork can transfer an open tape to a sibling while the bank
        // still holds its pending source. Append a legal framebuffer snapshot.
        LOp copy{};copy.rect[2]=width;copy.rect[3]=height;
        retain_source_copy(*source,copy);
        ++seal.picture;
        publish_visual_scene(seal);
        const auto revised=take_visual_scene(seal.picture,layout,1);
        need(revised && revised->scene!=fixed->scene &&
             static_cast<const OwnedScene &>(*revised->scene).actions.size()==fixed_scene.actions.size()+1,
             "a write after a fixed selection seals the new roster independently");
        bank->published_scene=source;
        seal.motion_epoch=LV.motion_epoch;
        ++seal.picture;
        publish_visual_scene(seal);
        const auto live=take_visual_scene(seal.picture,layout,2);
        need(live && !live->fixed_sample_ns,"promote the bank to timed canvas visibility");
        const auto &live_scene=static_cast<const OwnedScene &>(*live->scene);
        need(paint(live_scene,nullptr,false,1)!=full,"new roster observes canvas activation at time two");
        need(paint(fixed_scene,nullptr,false,1)==full,"previous fixed publication retains all canvas pixels");
        need(paint(live_scene,nullptr,false,2)==full,"live canvas paints the same RGBA and depth at activation");
        seal.motion_epoch=0;
        ++seal.picture;
        publish_visual_scene(seal);
        const auto unselected=take_visual_scene(seal.picture,layout,3);
        need(unselected && unselected->fixed_sample_ns==1,"reselected bank keeps its authored timestamp after live display");
        const auto &reselected=static_cast<const OwnedScene &>(*unselected->scene);
        need(paint(reselected,nullptr,false,*unselected->fixed_sample_ns)==full,
             "reselected fixed bank paints authored ink and depth before its live Canvas activation");

        auto following=feedback(15);
        following->continuity=LV.motion_epoch;
        following->source_time_ns=2;
        bank->published_scene=following;
        bank->defer_visual(following);
        const auto clean=paint(*following,nullptr,false,2);
        ++seal.picture;
        seal.motion_epoch=LV.motion_epoch;
        publish_visual_scene(seal);
        const auto fading=take_visual_scene(seal.picture,layout,3);
        need(fading && paint(*following,nullptr,false,2)!=clean,"live output keeps the old visible ink until retirement");
        ++seal.picture;
        seal.motion_epoch=0;
        publish_visual_scene(seal);
        const auto physical=take_visual_scene(seal.picture,layout,4);
        need(physical && physical->fixed_sample_ns==2,"reselected replacement keeps its authored time");
        const auto &replacement=static_cast<const OwnedScene &>(*physical->scene);
        need(paint(replacement,nullptr,false,*physical->fixed_sample_ns)==clean,
             "a fixed bank with no authored Canvas never imports live roster ink");
    }
    auto a=with_canvas(8,near), b=with_canvas(15,near), c=with_canvas(15,moved);
    auto toggle=moved;
    toggle.events=std::make_shared<OwnedScene::CanvasEvents>(OwnedScene::CanvasEvents{
        {0,moved.ink,moved.bounds},{2,{},{}},{3,moved.ink,moved.bounds}});
    auto timed=with_canvas(15,toggle);
    {
        const auto expected=paint(*timed,nullptr,false,1);
        timed->source_time_ns=1;
        auto bank=make_gen(width,height,width,height);
        bank->defer_visual(timed);
        const auto enc=at1VkBeginEncoding(g_device);
        measure_world=true;
        const auto before=world_raster_draws;
        materialize_visual_surface(enc,*bank,true);
        measure_world=false;
        need(world_raster_draws==before,"a physical read reuses the submitted Canvas and Screen raster");
        const auto &receipt=bank->source_paint.recording;
        need(receipt && !bank->source_paint.raster_current &&
             timed->reuse_recording(*timed,*receipt,3) && !timed->reuse_recording(*timed,*receipt,2),
             "source color reuse follows Canvas visibility at the requested sample");
        const auto buffer=read_planes(enc,bank->color,bank->depth_owner->integer,bank->depth);
        const auto producing=submit_replay(enc,"submit ordered physical scene transfer");
        std::array<unsigned,3*width*height> actual;
        need(buffer.read(sizeof actual,actual.data(),producing) && actual==expected,
             "the source reader receives the submitted RGBA, R32 and D32 samples");
        hw::scene_submitted();

        // The visual slot still holds time one. The second source tape
        // authors no ink for this Canvas, so its physical pixels need a
        // separate recording even though the same live events describe both.
        auto next_source=std::make_shared<OwnedScene>(*timed);
        next_source->source_time_ns=2;
        std::get<OwnedScene::Canvas>(next_source->actions[2]).ink.reset();
        bank->defer_visual(next_source);
        const auto changed=at1VkBeginEncoding(g_device);
        measure_world=true;
        materialize_visual_surface(changed,*bank,true);
        measure_world=false;
        const auto new_receipt=bank->source_paint.recording;
        need(world_raster_draws>before && new_receipt &&
             timed->reuse_recording(*next_source,*new_receipt,2) && !timed->reuse_recording(*next_source,*new_receipt,3),
             "the independently painted physical sample presents only its actual operands");
        const auto changed_pixels=read_planes(changed,bank->color,bank->depth_owner->integer,bank->depth);
        const auto changed_producing=submit_replay(changed,"submit the changed physical operands");hw::scene_submitted();
        need(changed_pixels.read(sizeof actual,actual.data(),changed_producing) && actual==paint(*timed,nullptr,false,2),
             "the changed physical bank matches all color and depth samples of its live equivalent");
    }
    const auto check_change=[&](OwnedScene &from,OwnedScene &to,std::int64_t old_time,std::int64_t time,
                                std::array<unsigned,4> expected_area) {
        const auto old=paint(from,nullptr,false,old_time);
        const auto changed=paint(to,&from,false,time);
        need(sprite_clear_area==expected_area && to.changed_bounds(*target)==expected_area,
             "only the changed Screen draws and intersecting visible canvas are replayed");
        need(changed!=old && changed==paint(to,nullptr,false,time),
             "canvas order, appearance, movement and retirement match full RGBA, R32 and D32");
    };
    check_change(*a,*b,1,1,{7,7,17,10});
    check_change(*b,*c,1,1,{19,12,14,8});
    check_change(*c,*timed,1,2,{25,12,8,8});
    check_change(*timed,*timed,2,3,{25,12,8,8});
    const auto edge=capture_ink(26,18,3);
    auto chain_a=with_canvas(8,near),chain_b=with_canvas(15,near);
    for (const auto &scene:{chain_a,chain_b})scene->actions.insert(scene->actions.begin()+1,edge);
    // The later label overlaps this patch. The earlier label lies beyond it.
    check_change(*chain_a,*chain_b,1,1,{7,7,17,10});
    // Change only the opacity certificate, keeping all GPU texels identical.
    // Both smaller middle sprites are fully hidden beneath the fractionally
    // positioned foreground. Removing it must expose their original colors.
    auto unknown=make_sampled_texture(g_device,At1VkTextureFormat_RGBA8Unorm,1,1,1);
    need(at1VkUploadRgba8MipChain(g_device,unknown->texture,1,&mip),"upload reference foreground texel");
    auto layered=make_scene(15,{},ink),uncertified=make_scene(15,{},unknown);
    const auto layers=paint(*layered,nullptr);
    need(layers==paint(*uncertified,nullptr),"opaque cover preserves every RGBA sample of the blended reference");
    need(!layered->geometry->bounds[1].area() && !layered->geometry->bounds[2].area() &&
         uncertified->geometry->bounds[1].area() && uncertified->geometry->bounds[2].area(),
         "only certified opaque coverage removes both earlier sprites");
    paint(*layered,nullptr);
    need(paint(*next,layered.get())==changed,"uncovering a retained layer restores the obscured samples");
    // The fractional overlay has a distinct setup from the two opaque draws.
    // Its old neutral texel is an independent reference for the untextured tint.
    for (bool specialized : {false, true}) {
        auto fade_scene=make_scene(8);
        auto &fade=std::get<OwnedScene::Draw>(fade_scene->actions.back());
        auto &setup=fade_scene->held_setups.at(fade.setup_index);
        need(setup[51]==0,"the fade reads the previous RGB");
        setup[0]&=~(2u|16u);
        fade.texture.reset();
        fade.run.look.ct24_sprite=specialized;
        need(paint(*fade_scene,nullptr,false)==original,
             "untextured CT24 tint preserves every signed source-over result");
    }
    const std::array mask_pixels{0x00808080u,0x80808080u};
    const At1VkRgba8MipData mask_mip{mask_pixels.data(),mask_pixels.size()};
    const auto masked=[&](bool certify) {
        auto mask=make_sampled_texture(g_device,At1VkTextureFormat_RGBA8Unorm,2,1,1);
        need(at1VkUploadRgba8MipChain(g_device,mask->texture,1,&mask_mip),"upload masked sprite");
        mask->alpha=pc_material::alpha_range(mask_pixels,certify ? &mask->binary_level_zero : nullptr);
        return make_scene(15,mask);
    };
    auto reference=masked(false),cutout=masked(true);
    need(reference->held_setups.back()[51]==0 && cutout->held_setups.back()[51]==5,
        "only certified binary point samples replace the destination snapshot");
    const auto result=paint(*cutout,nullptr);
    need(result==paint(*reference,nullptr) && (result[6*width+33]&255u)==10 && (result[6*width+42]&255u)==220,
        "transparent and opaque texels match the signed destination blend");
    bool binary=true;
    pc_material::alpha_range(std::array{0u,0x40000000u,0x80000000u},&binary);
    need(!binary,"an intermediate alpha invalidates the binary classification");
}

// The source and replay canvas shaders both select their alpha lane from
// uniform word 11. Follow that lane across a restored bank and its COW fork.
static void canvas_then_rgb24_clear() {
    using namespace live;
    const auto vertex=std::uint32_t(LV.vertices.size()),run=std::uint32_t(LV.runs.size());
    const auto setup_words=LV.setups.size();
    LV.setups.resize(setup_words+kHwSetup);
    LV.vertices.push_back({.r=13,.g=27,.b=41,.si=std::uint32_t(setup_words/kHwSetup)});
    LV.runs.emplace_back().first_vertex=vertex;
    std::array<ScenePartyParam,2> params{};
    params[1][11]=1;
    for(const bool uniform:{false,true})for(const unsigned canvas:{0u,1u}) {
        Gen original,fork;
        auto saved=std::make_shared<SceneSurfaceValue>();
        saved->color={0x57010203u,uniform ? 0x57234567u : 0x81234567u};
        std::array<LOp,5> ops{};
        ops[0].kind=LOp::SurfaceRestore;ops[0].g=&original;ops[0].surface=saved;
        ops[0].surface_layout.color=true;
        // An independent depth restore must not discard the color alpha proof.
        ops[1].kind=LOp::SurfaceRestore;ops[1].g=&original;ops[1].surface=saved;
        ops[1].surface_layout.color=false;ops[1].surface_layout.depth=true;
        ops[2].kind=LOp::SceneCanvas;ops[2].g=&original;ops[2].param=canvas*sizeof(ScenePartyParam);
        ops[3].kind=LOp::SceneFork;ops[3].src=&original;ops[3].g=&fork;
        auto &clear=ops[4];clear.kind=LOp::Draw;clear.g=&fork;clear.picture_layout=1;
        clear.motion_seed=true;clear.full_rgb_overwrite=true;clear.motion_epoch=LV.motion_epoch;
        clear.run_first=run;clear.run_count=1;
        resolve_uniform_clears(ops,~0u,params);
        if(uniform && canvas) {
            need(clear.motion_clear==std::array<std::uint8_t,4>{13,27,41,87},
                "masked canvas keeps the restored alpha for the next RGB24 clear");
        } else {
            need(!clear.motion_clear,"mixed or writable alpha requires the original physical prefix");
        }
    }
    LV.runs.pop_back();LV.vertices.pop_back();LV.setups.resize(setup_words);
}

// Source sprites carry immutable image/palette selections through the actual
// generic scene recorder. The same TEX0 may select independent resources.
void native_source_sprite_pixels() {
    canvas_then_rgb24_clear();
    retained_source_over_sprites();
    hse_chart_events();
    namespace display=::at1::display_resources;
    namespace source=::at1::hud_source;
    constexpr unsigned width=640,height=448,texture_size=16;
    constexpr std::uint64_t image_a=at1_tim2_transfer::kNativeSourceBit|0x31001u;
    constexpr std::uint64_t image_b=at1_tim2_transfer::kNativeSourceBit|0x31002u;
    constexpr std::uint64_t palette_id=at1_tim2_transfer::kNativeSourceBit|0x32001u;
    const auto pixel=[](unsigned version,unsigned x,unsigned y) {
        return 0x80000000u|((version*47u+x*7u+y*3u)&255u)|
            (((version*23u+x*5u+y*13u)&255u)<<8)|(((version*31u+x*11u+y*17u)&255u)<<16);
    };
    source::enabled.store(true);
    unsigned wrong_pixels=0;
    for(unsigned transform=0;transform<7;++transform)for(unsigned format:{PSMCT32,PSMCT16,PSMCT16S,PSMT8}) {
        const bool indexed=format==PSMT8,packed16=format==PSMCT16 || format==PSMCT16S;
        const bool atlas_edges=transform==4 || transform==6;
        const bool blended=transform>=5;
        const bool writes_depth=transform==5 && format==PSMCT32;
        constexpr unsigned clear=0x80123456u, alpha=93u;
        const auto texel=[&](unsigned version,unsigned x,unsigned y) {
            if(!atlas_edges)return pixel(version,x,y);
            return x>=3 && x<=6 ? 0x80c08840u+version*8u : 0x803000f0u;
        };
        gpu::restore_display(nullptr);
        gpu::wait_idle();gpu::reset_native_images();
        hw::scene_reset(true);
        hw::scene_extent(width,height,width,height);hw::scene_surface_bindings({});
        display::Owner owner;
        const auto resources=owner.initialize(0xade000,1,
            {width,height,display::ColorFormat::rgb8,display::DepthFormat::unsigned16},
            {width,height,true,false});
        gpu::publish_display(owner.turn(0,{true,clear,0},true));
        auto state=gpu::state(140u*32u,PSMCT24);
        state.prim=0x116u;state.texa=0x8000000080ull; // FST, textured DECAL, no blending
        auto &context=state.ctx[0];
        context.native_color=resources->colors[0].value;context.native_depth=resources->depth.value;
        context.native_width=width;context.native_height=height;
        context.frame=140u|(10ull<<16)|(std::uint64_t(PSMCT24)<<24);
        context.zbuf=280u|(std::uint64_t(PSMZ16S&15u)<<24)|(1ull<<32);
        if(writes_depth)context.zbuf&=~(1ull<<32);
        context.xyoffset=(1728u*16u)|(std::uint64_t(1824u*16u)<<32);
        context.scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
        // Deliberately alias the destination in the old address model.
        // A native asset must never turn into framebuffer feedback.
        context.tex0=(140u*32u)|(std::uint64_t(indexed?2u:1u)<<14)|
            (std::uint64_t(format)<<20)|(4ull<<26)|(4ull<<30)|(1ull<<34)|(1ull<<35)|
            (std::uint64_t(140u*32u)<<37)|(1ull<<61);
        if(blended) {
            state.prim|=1u<<6; // ABE
            context.tex0&=~(3ull<<35); // MODULATE component and alpha
            context.test=0x30000; // Z enabled, ALWAYS, masked writes
            context.alpha=transform==5 ? 0x44u : 0x48u; // (Cs-Cd)*As+Cd or Cs*As+Cd
        }
        context.clamp=0; // mirrored retail UVs include one repeat period
        if(atlas_edges)context.tex1=1u<<5; // linear magnification
        if(transform==6)context.tex1|=1u<<6; // same filter for minification, no mip policy
        const auto publish=[&](std::uint64_t object,unsigned version,unsigned bank) {
            std::vector<std::uint8_t> bytes(texture_size*texture_size*(indexed?1u:packed16?2u:4u));
            for(unsigned y=0;y<texture_size;++y)for(unsigned x=0;x<texture_size;++x) {
                const auto i=y*texture_size+x,color=texel(version,x,y);
                if(indexed)bytes[i]=std::uint8_t(i);
                else if(packed16) {
                    const std::uint16_t cell=0x8000u|((color>>3)&31u)|(((color>>11)&31u)<<5)|(((color>>19)&31u)<<10);
                    std::memcpy(bytes.data()+i*2,&cell,2);
                } else std::memcpy(bytes.data()+i*4,&color,4);
            }
            gpu::publish_image({{object,0,0},16,16,format,bytes});
            if(indexed) {
                std::array<unsigned,256> entries{};
                for(unsigned i=0;i<256;++i)
                    entries[(i&~24u)|((i&8u)<<1)|((i&16u)>>1)]=texel(version,i%16,i/16);
                gpu::publish_image({{palette_id,1,bank},16,16,PSMCT32,
                    {reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries}});
            }
        };
        ++::ps2::renderer::g_setup_generation;
        const auto draw=[&](unsigned ordinal,std::uint64_t object,unsigned bank) {
            const double size=transform==3?32:16;
            const bool mirror=(ordinal&1u)!=0;
            const auto u=atlas_edges ? (mirror ? 22.5 : 3.5) : (transform==1 ? 31.5 : .5);
            const auto du=atlas_edges ? (mirror ? -4. : 4.) : (transform==1 ? -16. : 16.);
            auto vertices=gpu::make_sprite({double(1728+ordinal*32),1824,size,size,
                u,transform==2?31.5:.5,du,transform==2?-16.:16.},0x80808080u);
            if(blended)for(auto &vertex:vertices)vertex.a=alpha;
            if(writes_depth)for(auto &vertex:vertices)vertex.z=0x497au;

            source::TextureSource sample{context.tex0,{object,0,0},{}};
            if(indexed)sample.palette={{palette_id,1,bank},0,256,0,0,scene_source::PaletteSource::Order::index8};
            const auto period=mirror ? texture_size : 0u;
            // Keep the last sprite unbounded to check that the edge policy
            // lives with its draw and that this fixture exposes outside taps.
            gpu::draw(state,vertices.data(),2,sample,atlas_edges && ordinal<3 ? (period+3)|((period+7)<<16) : 0);

        };
        publish(image_a,1,0);publish(image_b,2,1);
        draw(0,image_a,0);draw(1,image_b,1);draw(2,image_a,0);
        // The clipped and unclipped atlas draws share the same resident
        // binding and setup. Other cases exercise image revision retention.
        if(!atlas_edges)publish(image_a,3,0);
        draw(3,image_a,0);
        gpu::retire_images(image_a);gpu::retire_images(image_b);gpu::retire_images(palette_id);
        for(unsigned ordinal=0;ordinal<4;++ordinal) {
            const auto tiles=gpu::capture_span({resources,resources->colors[0],ordinal*2,1});
            const auto actual=tiles.rgb();
            need(actual.size()==768,
                "capture source-owned sprite after image retirement");
            if(writes_depth && !ordinal) {
                const auto bank=resources->colors[0].value;
                const auto surface=hw::scene_read_surface(bank);
                const auto encoder=at1VkBeginEncoding(g_device);
                const vulkan_test::Readback buffer(g_device,512);
                hw::scene_export_depth(encoder,bank);
                for(unsigned plane=0;plane<2;++plane) {
                    copy_to_buffer(encoder,plane ? surface.depth : surface.integer,buffer.get(),{1,1,1},{plane*256u,256,1},
                        plane ? At1VkTextureAspect_DepthOnly : At1VkTextureAspect_Undefined,{8,8,0});
                }
                const auto producing=submit_replay(encoder,"submit flat sprite depth read");
                std::array<unsigned,65> words{};
                need(buffer.read(sizeof words,words.data(),producing) && words.front()==0x497au &&
                     words.back()==std::bit_cast<unsigned>(float(0x497a)/16777216.f),
                     "CT24 textured sprite preserves exact R32 and fixed-function D32");
            }
            const auto version=ordinal==1 ? 2u : ordinal==3 && !atlas_edges ? 3u : 1u;
            for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x) {
                // The stretched rectangle keeps its existing continuous
                // chart: floor(.5 + (pixel + .5)/2). Unit sprites own
                // exact source cells, including either mirrored axis.
                const auto tx=transform==1?15-x:transform==3?(x+1)/2:x;
                const auto ty=transform==2?15-y:transform==3?(y+1)/2:y;
                const auto sampled=texel(version,atlas_edges ? 3 : tx,ty)&
                    (packed16?0xfff8f8f8u:0xffffffffu);
                auto expected=sampled;
                if(blended) {
                    expected=0;
                    for(unsigned lane=0;lane<3;++lane) {
                        const int src=(sampled>>(lane*8))&255u, dst=(clear>>(lane*8))&255u;
                        const int factor=transform==5 ? src-dst : src;
                        const auto code=std::clamp(dst+((factor*int(alpha))>>7),0,255);
                        expected|=unsigned(code)<<(lane*8);
                    }
                }
                if(atlas_edges && ordinal==3 && x>=12) {
                    if(x==15)need(actual[(y*16+x)*3]!=std::uint8_t(expected),
                                  "unbounded sprite still blends the adjacent atlas color");
                    continue;
                }
                for(unsigned lane=0;lane<3;++lane) {
                    if(actual[(y*16+x)*3+lane]!=std::uint8_t(expected>>(lane*8))) {
                        if(wrong_pixels++<40)std::cerr<<"sprite pixel format="<<format<<" transform="<<transform<<" ordinal="<<ordinal
                            <<" xy="<<x<<','<<y<<" lane="<<lane<<" actual="
                            <<unsigned(actual[(y*16+x)*3+lane])<<" expected="<<unsigned(std::uint8_t(expected>>(lane*8)))<<'\n';
                    }
                }
            }
        }
    }
    physical_world_operands();
    retained_sprite_damage_pixels();
    source::enabled.store(false);
    need(!wrong_pixels,"source sprite changed nearest texels, image identity or palette generation");
    std::cout<<"native source sprite pixels PASS: CT32/CT16/CT16S/T8, palette revisions, mirrored/stretched draws and linear atlas edges\n";
}
