// Inputs of one physical World draw, in an ordered run whose caller owns the
// starting color/depth and depth representation. WorldInstance objects are
// republished independently of their immutable mesh and material resources.
struct PhysicalWorldOperand {
    std::shared_ptr<const WorldMesh> mesh;
    std::shared_ptr<const WorldMaterial> material;
    std::shared_ptr<const DecodedTexture> texture;
    WorldDrawParameters parameters;
    WorldCameraUniform camera;
    pc_material::Material recipe;
    std::array<std::uint32_t,4> scissor;
    // Keep sampled model constants out of ordinary field entries. The program
    // includes the final camera, normal, skin and light values read by shaders.
    std::shared_ptr<const WorldModelUniform> program;
    bool operator==(const PhysicalWorldOperand &) const = default;
};

// A room's mutable camera channel can publish at the same timestamp. Keep
// the exact observation used to choose a cached visual background for its
// subsequent raster and presentation receipt.
struct PrefixWorldSample {
    const SceneWorldDraw *source{};
    std::unique_ptr<SceneWorldDraw> evaluated;
    scene_source::Camera camera;
    const SceneWorldDraw &draw() const { return evaluated ? *evaluated : *source; }
};

std::optional<PhysicalWorldOperand> physical_world_operand(
        OwnedScene::WorldPose &pose,const OwnedScene::World &world,const Gen &target,std::int64_t time,const auto &room_outside,
        const PhysicalWorldOperand *prior=nullptr,std::vector<PrefixWorldSample> *samples=nullptr,
        bool physical=false,bool authored_samples=false) {
    if (time<0 || !world.object || !world.visible(time,authored_samples)) return {};
    const auto &node=world.resource_at(time,authored_samples);
    if (!node.mesh || !node.mesh->source || !node.material || node.sampled_surface ||
        !node.source.object.geometry) return {};
#ifdef _WIN32
    if (node.player_qa_source && at1_input_response::enabled()) return {};
#endif
    const auto &sample=OwnedScene::sample_world(pose,world,node,time,physical);
    if (samples) {
        auto &saved=samples->emplace_back();
        saved.source=&node.source;
        saved.camera=*pose.view;
        if (&sample!=saved.source) saved.evaluated=std::make_unique<SceneWorldDraw>(sample);
    }
    // A culled member contributes no samples to any attachment. The recording
    // shares this exact sampled aperture with the remaining World actions.
    if(room_outside(node.source,sample.object,*pose.view))return PhysicalWorldOperand{};
    const auto &authored=sample.object;
    if (authored.program) {
        // The selector observes the prefix before the commands are recorded.
        // A live pose can be republished at the same timestamp between them.
        const auto live_camera=[](const auto &state){return state && state->camera_updates;};
        if (authored.program->uv || authored.animation || authored.visual_updates || authored.placement_updates ||
            live_camera(authored.visual) || live_camera(authored.placement_visual) ||
            std::ranges::any_of(authored.program->blend_animation,[](const auto &bone){return bool(bone.animation);}))
            return {};
    }
    if (!sample.object.geometry) return {};
    resolve_world_texture(node);
    const auto &material=*node.material;
    const auto &texture=material.replacement ? material.replacement->texture : node.sampled_texture();
    if ((material.replacement || sample.native_image) && !texture) return {};
    std::optional<WorldDrawParameters> evaluated;
    const auto &parameters=sampled_world_uniform(evaluated,node,sample,target,physical);
    const auto &camera=*pose.view;
    // A pose can change the compiled coverage/depth recipe even when it
    // keeps the same material. Snapshot the chosen recipe by value.
    std::shared_ptr<const WorldModelUniform> program;
    static const WorldModelUniform field{};
    if (sample.object.program) {
        const auto current=world_model_uniform(sample.object);
        program=prior && prior->program && *prior->program==current ? prior->program :
            std::make_shared<const WorldModelUniform>(current);
    }
    const auto &plan=world_pc_material(node,sample,parameters,program ? *program : field,physical);
    return PhysicalWorldOperand{node.mesh,node.material,texture,parameters,
        {camera.view,camera.projection},plan.material,node.scissor,std::move(program)};
}
