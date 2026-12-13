// CPU cost of the same sampled execution used by the output recorder. The
// inputs use production camera/actor curves and HiP hierarchy/skin math;
// the comparison evidence is prepared independently through evaluate().
namespace scene_observation_test {
using namespace live;
namespace hip=::ps2::hip_pose;
constexpr auto identity=pc_material_test::identity;
constexpr scene_source::VisualTime beginning{1,0},ending{1,16'666'666};
constexpr std::array<std::int64_t,4> sample_times{2'000'000,6'000'000,10'000'000,14'000'000};

scene_source::Camera camera(bool end) {
    scene_source::Camera value;
    value.identity=71;value.generation=1;value.sample=end ? 2 : 1;
    value.time=end ? ending : beginning;
    const auto angle=end ? .23f : 0.f,c=std::cos(angle),s=std::sin(angle);
    value.axes={scene_source::Vector{c,s,0,0},scene_source::Vector{-s,c,0,0},identity[2]};
    value.eye={end ? 8.f : 0.f,end ? 3.f : 0.f,0,1};value.bias_zoom={0,0,1,0};
    value.view=scene_camera::view_from_pose(value.axes,value.eye,value.bias_zoom);
    value.projection=identity;
    return value;
}

std::shared_ptr<const scene_source::WorldAnimation> skeleton(unsigned actor) {
    constexpr unsigned bones=32;
    std::vector<hip::HierarchyJoint> hierarchy;
    for(unsigned joint=0;joint<bones;++joint)hierarchy.push_back({joint,joint ? (joint-1)/2 : ~0u,{}});
    auto topology=std::make_shared<const hip::SkeletonTopology>(std::move(hierarchy));
    const hip::LocalJoint rest{{0,0,0,1},{},{1,1,1,0}};
    std::vector<hip::LocalJoint> from(bones,rest),to=from;
    std::vector<hip::JointTransform> exact(bones,{identity,identity});
    for(unsigned joint=0;joint<bones;++joint) {
        const auto scale=float(actor+joint+1)*.003f;
        to[joint].translation={scale,scale*.5f,0,1};
        to[joint].euler={scale,scale*.7f,-scale*.3f,0};
        to[joint].scale={1.f+scale,1.f+scale*.25f,1,0};
    }
    for(const auto &joint:topology->order) {
        const auto &parent=joint.parent==~0u ? identity : exact[joint.parent].world;
        const auto &normal=joint.parent==~0u ? identity : exact[joint.parent].normal;
        exact[joint.ordinal]=hip::compose_joint(to[joint.ordinal],joint.pivot,parent,normal,0);
    }
    return std::make_shared<const hip::VisualSkeletonTimeline>(hip::VisualSkeletonPose{
        topology,std::make_shared<const std::vector<hip::LocalJoint>>(std::move(to)),
        std::make_shared<const hip::ExactClipPose>(std::move(exact)),{},
        std::make_shared<const std::vector<hip::LocalJoint>>(std::move(from)),
        beginning,ending,{ending,ending,identity,identity},{},0});
}

struct Fixture {
    enum class Kind {held,camera_only,curves,skin};
    struct Evidence {
        OwnedScene::WorldSamples painted;
        std::vector<scene_source::WorldSample> values;
        std::vector<WorldModelUniform> models;
    };
    OwnedScene scene;
    std::array<Evidence,sample_times.size()> expected;

    explicit Fixture(Kind kind,unsigned actors=8,unsigned parts=12) {
        visual_state::CameraOwner cameras;
        cameras.publish(camera(false));const auto view=cameras.publish(camera(true));
        for(unsigned actor=0;actor<actors;++actor) {
            const auto pose=kind==Kind::skin ? skeleton(actor) : nullptr;
            auto program=std::make_shared<scene_source::WorldModelState>();
            program->program=3;program->camera=scene_camera::multiply(camera(true).projection,camera(true).view);
            program->normal=identity;program->color={1,1,1,1};
            if(kind==Kind::camera_only)program->color[2]=float(actor+1);
            if(pose) {
                auto skin=std::make_shared<scene_source::WorldSkin>();
                for(unsigned j=0;j<skin->joints.size();++j)skin->joints[j]={pose,28+j,identity,ending};
                program->skin=std::move(skin);
            }
            visual_state::ActorOwner placement;
            scene_source::WorldActorPose before{{float(actor),0,0,1},{identity[0],identity[1],identity[2]},0x80808080u};
            auto after=before;after.anchor[0]+=5;after.anchor[1]=3;after.billboard=camera(true).axes;
            placement.publish(before,beginning);
            const auto actor_curve=placement.publish(after,ending);
            for(unsigned part=0;part<parts;++part) {
                auto node=std::make_shared<WorldInstance>();
                auto &draw=node->source.object;
                draw.resource=1+actor*parts+part;draw.instance=draw.resource;draw.lifetime=1;
                draw.program=program;draw.source.camera=camera(true);draw.space=scene_source::WorldSpace::world;
                draw.model=identity;draw.model[3][0]=float(part)*.25f;
                draw.billboard={identity[0],identity[1],identity[2]};
                if(kind==Kind::camera_only) {
                    draw.geometry=std::make_shared<scene_source::WorldGeometry>();
                    visual_state::ObjectOwner local;
                    draw.visual=std::make_shared<const scene_source::VisualWorldState>(scene_source::VisualWorldState{
                        ending,local.publish(draw,beginning),{},view});
                } else if(kind!=Kind::held) {
                    visual_state::ObjectOwner local;
                    auto from=draw,to=draw;
                    to.model=hip::compose_joint({{float(part)*.25f,1,0,1},{.2f,.15f,.1f,0},{1.1f,1,1,0}},
                        {},identity,identity,0).world;
                    local.publish(from,beginning);
                    const auto object_curve=local.publish(to,ending);
                    draw.visual=std::make_shared<const scene_source::VisualWorldState>(scene_source::VisualWorldState{
                        ending,object_curve,actor_curve,view});
                }
                draw.animation=pose;draw.animation_joint=20+part%12;
                node->program=std::make_shared<WorldProgram>(world_model_uniform({draw,draw.source.camera}));
                scene.actions.emplace_back(OwnedScene::World{std::move(node)});
            }
        }
        for(unsigned phase=0;phase<sample_times.size();++phase) {
            auto &proof=expected[phase];
            proof.values.reserve(scene.actions.size());proof.models.reserve(scene.actions.size());
            visual_state::SceneSampleScope scope(nullptr,false,{}, {},sample_times[phase]);
            for(const auto &action:scene.actions) {
                const auto &node=*std::get<OwnedScene::World>(action).object;
                auto &value=proof.values.emplace_back(visual_state::evaluate(node.source.object,sample_times[phase]));
                const SampledWorld sample(node.source.object,value,value.camera,&value);
                auto &model=proof.models.emplace_back(world_model_uniform(sample.model(),sample_times[phase]));
                proof.painted.append(node,sample,model,false);
            }
        }
    }
};

void equal(const OwnedScene::Execution::WorldValue &value,const scene_source::WorldSample &expected) {
    const auto &sample=value.sample();
    need(sample.pose==static_cast<const scene_source::WorldPose &>(expected),"execution keeps the exact interpolated pose");
    need(sample.camera==expected.camera,"execution keeps the exact sampled camera");
    need(bool(sample.normal)==bool(expected.normal) && (!sample.normal || *sample.normal==*expected.normal),
         "execution keeps the sampled skeletal normal");
    need(bool(sample.skin)==bool(expected.skin) && (!sample.skin || *sample.skin==*expected.skin),
         "execution keeps the sampled skin palette");
}

void verify(Fixture &fixture) {
    for(unsigned phase=0;phase<sample_times.size();++phase) {
        visual_state::SceneSampleScope scope(nullptr,false,{}, {},sample_times[phase]);
        OwnedScene::Execution execution(fixture.scene,sample_times[phase]);
        static_assert(!std::is_move_constructible_v<OwnedScene::Execution::WorldValue>);
        const auto &first=execution.world(0);
        const auto &program=execution.model(first);
        for(unsigned i=0;i<fixture.scene.actions.size();++i) {
            const auto &value=execution.world(i);
            equal(value,fixture.expected[phase].values[i]);
            need(execution.model(value)==fixture.expected[phase].models[i],"sampled model coefficients equal direct evaluation");
        }
        // Growing the page tables must leave both borrowed views intact.
        need(&execution.world(0)==&first && &execution.model(first)==&program,
             "camera, pose and coefficient storage is stable through roster growth");
        equal(first,fixture.expected[phase].values[0]);
        need(program==fixture.expected[phase].models[0],"first model is still the selected one");
    }
}

double cpu_us() {
#ifdef CLOCK_THREAD_CPUTIME_ID
    timespec time{};need(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&time)==0,"sample CPU clock");
    return double(time.tv_sec)*1.e6+double(time.tv_nsec)*.001;
#else
    return double(std::clock())*1.e6/double(CLOCKS_PER_SEC);
#endif
}

void benchmark(Fixture &fixture,const char *kind) {
    enum class Route {stable,first,tail};
    constexpr unsigned decisions=32;
    for(const auto [route,label]:std::array{std::pair{Route::stable,"stable"},
            std::pair{Route::first,"first"},std::pair{Route::tail,"tail"}}) {
        auto evidence=fixture.expected;
        if(route!=Route::stable)for(auto &proof:evidence) {
            const auto index=route==Route::first ? 0u : unsigned(fixture.scene.actions.size()-1);
            auto &entry=proof.painted.entries[index];
            entry.local=proof.painted.locals.size();
            auto &wrong=proof.painted.locals.emplace_back(proof.values[index]);
            wrong.model[3][0]+=1;
        }
        visual_state::SceneSampler sampler;
        for(unsigned batch=0;batch<10;++batch) {
            std::uint64_t digest=14695981039346656037ull;
            at1::vulkan_scene::VisualScene::Sample::Work work;
            const auto started=cpu_us();
            for(unsigned decision=0;decision<decisions;++decision) {
                const auto phase=decision%sample_times.size();
                const auto time=sample_times[phase];
                visual_state::SceneSampleScope scope(&sampler,true,{}, {},time);
                OwnedScene::Execution execution(fixture.scene,time);
                const auto consume=[&](const auto &value,const auto &model) {
                    const auto &sample=value.sample();
                    digest=(digest^std::bit_cast<std::uint32_t>(sample.pose.model[3][0]))*1099511628211ull;
                    digest=(digest^std::bit_cast<std::uint32_t>(sample.camera.view[3][1]))*1099511628211ull;
                    digest=(digest^std::bit_cast<std::uint32_t>(model.blend[0][0][0]))*1099511628211ull;
                };
                const auto probe=[&](bool selected) {
                    const auto &proof=evidence[phase];
                    for(unsigned i=0;i<fixture.scene.actions.size();++i) {
                        const auto &value=execution.world(i);
                        if(!proof.painted.matches(proof.painted.entries[i],value.sample()))return false;
                        const auto &model=execution.model(value);
                        if(model!=proof.models[i])return false;
                        if(selected)consume(value,model);
                    }
                    return true;
                };
                if(route==Route::stable)need(probe(true),"unchanged real-math output reuses its exact evidence");
                else {
                    for(unsigned probe_index=0;probe_index<3;++probe_index)
                        need(!probe(false),"changed real-math output rejects its prior evidence");
                    for(unsigned i=0;i<fixture.scene.actions.size();++i) {
                        const auto &value=execution.world(i,true,false);
                        consume(value,execution.model(value));
                    }
                }
                work=execution.work();
                need(work.world_evaluations==fixture.scene.actions.size(),"each real-math World is evaluated once");
                need(work.retained_worlds==(route==Route::first ? 1 : fixture.scene.actions.size()),
                    "first mismatch leaves the consume-only suffix unretained");
            }
            const auto elapsed=cpu_us()-started;
            if(batch>=2)std::printf("SCENE_OBSERVATION case=%s-%s sample=%u worlds=%zu decisions=%u cpu_us=%.3f digest=%016llx\n",
                kind,label,batch-2,fixture.scene.actions.size(),decisions,elapsed,
                static_cast<unsigned long long>(digest));
        }
    }
}

void repeated_timestamp() {
    // Reuse and recording pin one value, but an independent publication may
    // change the same channel at exactly the same presentation timestamp.
    auto updates=std::make_shared<scene_source::VisualWorldChannel>();
    auto node=std::make_shared<WorldInstance>();
    auto &source=node->source.object;
    source.visual_updates=updates;
    const auto publish=[&](float x) {
        visual_state::ObjectOwner motion;
        auto draw=source;draw.model[3][0]=x;
        motion.publish(draw,beginning);
        updates->publish(std::make_shared<const scene_source::VisualWorldState>(
            scene_source::VisualWorldState{ending,motion.publish(draw,ending),{},{}}));
    };
    OwnedScene scene;
    scene.actions.emplace_back(OwnedScene::World(node));
    const auto time=sample_times.front();
    publish(3.f);
    {
        OwnedScene::Execution execution(scene,time);
        visual_state::SceneSampleScope scope(*execution.sampler);
        need(execution.world(0).sample().pose.model[3][0]==3.f,"first output observes current channel");
        publish(9.f);
        need(execution.world(0,true,false).sample().pose.model[3][0]==3.f,"recording retains probed pose");
    }
    OwnedScene::Execution next(scene,time);
    visual_state::SceneSampleScope scope(*next.sampler);
    need(next.world(0,true,false).sample().pose.model[3][0]==9.f,"new output reacquires the same-time revision");
}

void shared_camera_coefficients() {
    Fixture fixture(Fixture::Kind::camera_only,2,3);
    for(unsigned phase=0;phase<sample_times.size();++phase) {
        OwnedScene::Execution execution(fixture.scene,sample_times[phase]);
        const auto &expected=fixture.expected[phase].models;
        const auto &first=execution.world(0,true,false);
        const auto &scratch=execution.model(first);
        const auto digest=execution.world_visual_key(first,scratch);
        need(scratch==expected[0],"consume-only camera coefficient");
        const auto &saved=execution.model(execution.world(1));
        need(&saved!=&scratch && &execution.model(execution.world(2))==&saved,
             "borrow immutable camera coefficients only from stable storage");
        const auto &next=execution.world(3,true,false);
        const auto &changed=execution.model(next);
        need(execution.world_visual_key(next,changed)==execution.world_visual_key(next,expected[3]),
             "replacing transient coefficients also replaces their content key");
        const auto &again=execution.world(0);
        need(execution.world_visual_key(again,execution.model(again))==digest,
             "retained and consume-only keys agree");
        need(saved==expected[1] && execution.work().model_evaluations==4,
             "the next program cannot overwrite a retained camera product");
    }
}

void run() {
    shared_camera_coefficients();
    repeated_timestamp();
    for(const auto [kind,label]:std::array{std::pair{Fixture::Kind::held,"held"},
            std::pair{Fixture::Kind::camera_only,"camera"},
            std::pair{Fixture::Kind::curves,"curves"},std::pair{Fixture::Kind::skin,"skin"}}) {
        Fixture fixture(kind);verify(fixture);benchmark(fixture,label);
    }
    std::puts("PASS scene observations: real camera/actor/HiP math, skin palettes, stable observation pages and exact paint evidence.");
}
} // namespace scene_observation_test
