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
    bool operator==(const PhysicalWorldOperand &) const = default;
};

std::optional<PhysicalWorldOperand> physical_world_operand(
        const OwnedScene::World &world,const Gen &target,std::int64_t time,const auto &room_outside) {
    if (time<0 || !world.object || !world.visible(time)) return {};
    const auto &node=world.resource_at(time);
    if (!node.mesh || !node.mesh->source || !node.material || node.sampled_surface ||
        !node.source.object.geometry) return {};
#ifdef _WIN32
    if (node.player_qa_source && at1_input_response::enabled()) return {};
#endif
    OwnedScene::WorldPose pose;
    const auto &sample=OwnedScene::sample_world(pose,world,node,time);
    // A culled member contributes no samples to any attachment. The recording
    // shares this exact sampled aperture with the remaining World actions.
    if(room_outside(node.source,sample.object,*pose.view))return PhysicalWorldOperand{};
    // Programmed models can bind independently published UV data.
    if (sample.object.program || !sample.object.geometry) return {};
    const auto &material=*node.material;
    const auto &texture=material.replacement ? material.replacement->texture : node.texture;
    if ((material.replacement || sample.native_image) && !texture) return {};
    const auto parameters=world_uniform(sample,target,*node.mesh);
    const auto &camera=*pose.view;
    // A pose can change the compiled coverage/depth recipe even when it
    // keeps the same material. Snapshot the chosen recipe by value.
    const auto &plan=world_pc_material(node,sample,parameters,WorldModelUniform{});
    return PhysicalWorldOperand{node.mesh,node.material,texture,parameters,
        {camera.view,camera.projection},plan.material,node.scissor};
}
