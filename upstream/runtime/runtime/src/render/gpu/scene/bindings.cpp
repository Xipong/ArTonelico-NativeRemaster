// Material descriptor lifetime and world UV uploads.
#include "bindings.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

void OwnedScene::RecordingBindings::use(const std::shared_ptr<const Geometry> &next) {
    if(materials && geometry.lock()==next)return;
    materials=std::make_shared<SceneBindings>();
    geometry=next;
    field_ranges.clear();
    field_inputs.reset();
    field_depth_import.reset();
    color=depth=field_raster=nullptr;
}

SourceSceneBindings &source_scene_bindings() {
    // Recording, source handoff and device reset must share one descriptor
    // owner. A header-local cache would survive the reset in another unit.
    static SourceSceneBindings instance;
    return instance;
}

SourceSceneBindings &world_scene_bindings() {
    // Material/geometry pages make these descriptors independent of the
    // individual World material owner. Keep one bounded index across source
    // and interpolated frames, with actual resources retained by the group.
    static SourceSceneBindings instance;
    return instance;
}

WorldVertexBindings &world_vertex_bindings() {
    static WorldVertexBindings instance;
    return instance;
}

void release_retired_texture_bindings(const std::shared_ptr<DecodedTexture> &texture) {
    auto &screen=source_scene_bindings();
    auto &world=world_scene_bindings();
    auto &vertices=world_vertex_bindings();
    if(texture.use_count()!=1+screen.pins(texture.get())+world.pins(texture.get())+vertices.pins(texture.get()))return;
    screen.release_texture(texture.get());
    world.release_texture(texture.get());
    vertices.release_texture(texture.get());
}

SourceSceneBindings &world_candidate_bindings() {
    // A roster offset changes each dispatch. The three buffers and their
    // descriptor layout persist across recordings on the same device.
    static SourceSceneBindings instance;
    return instance;
}

FieldMetadataGroups &source_field_metadata_groups() {
    // Only the arena page descriptor is persistent; FieldBatch itself
    // contains raw pointers into the current tape and must stay local.
    static FieldMetadataGroups instance;
    return instance;
}

void reset_scene_binding_caches() {
    world_uv_output_bindings.reset();
    source_scene_bindings().clear();
    world_scene_bindings().clear();
    world_vertex_bindings().clear();
    world_candidate_bindings().clear();
    source_field_metadata_groups().reset();
}

At1VkDescriptorSet ordered_rigid_pose(const NativeBufferSlice &pose,SceneBindings &bindings) {
    if (!world_single_pose_roster) {
        constexpr std::array<std::uint32_t,8> zero{}; // header and candidate zero
        world_single_pose_roster=resident_buffer(std::span<const std::uint32_t>(zero),
            At1VkBufferUsage_Storage|At1VkBufferUsage_Vertex,"ordered world pose");
    }
    if (!world_single_pose_roster) return nullptr;
    SceneBindingKey key{};
    key.arena=world_single_pose_roster.get();key.view=pose.buffer;key.view_offset=pose.offset;
    bool hit=false;
    return bindings.get(key,[&] {
        std::array<At1VkDescriptorSetEntry,3> entries{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,
            AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        entries[0].binding=3;entries[0].buffer=key.arena;entries[0].size=32;
        entries[1].binding=4;entries[1].buffer=key.view;entries[1].offset=key.view_offset;
        entries[1].size=sizeof(WorldUniform);
        entries[2].binding=5;entries[2].buffer=LV.dummy_buf;entries[2].size=16;
        return make_group(LV.ctx.device,g_gpu.world_indirect_input,entries);
    },hit);
}

At1VkDescriptorSet create_scene_material_group(const SceneBindingKey &key) {
    At1VkDescriptorSetEntry entries[11]{};
    constexpr unsigned bindings[]{0,1,2,4,5,6,7,8,9,10,11};
    for (unsigned i=0;i<std::size(entries);++i) {
        entries[i]=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
        entries[i].binding=bindings[i];entries[i].size=AT1_VK_WHOLE_SIZE;
    }
    entries[0].buffer=key.setup; entries[1].buffer=key.arena; entries[2].buffer=key.view;
    entries[0].offset=key.setup_offset;entries[0].size=key.setup_size;
    entries[2].offset=key.view_offset;
    entries[2].size=key.world ? sizeof(WorldUniform) : 4*sizeof(float);
    entries[3].textureView=key.image; entries[4].sampler=key.sampler;
    entries[5].textureView=key.source; entries[6].textureView=key.destination; entries[7].textureView=key.depth;
    entries[8].buffer=key.program;entries[8].size=sizeof(WorldModelUniform);
    entries[9].buffer=key.uv_left ? key.uv_left : LV.dummy_buf;
    entries[10].buffer=key.uv_right ? key.uv_right : LV.dummy_buf;
    return make_group(g_gpu.ctx->device,key.world ? g_gpu.world_layout : g_gpu.render_layout,
        std::span(entries).first(key.world ? 11u : 8u));
}

At1VkDescriptorSet create_fork_alpha_group(std::uint64_t view_offset,At1VkTexture retained) {
    auto setup=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
    setup.binding=0;setup.buffer=LV.sbuf;setup.size=LV.raster_setup_bytes;
    auto viewport=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
    viewport.binding=2;viewport.buffer=LV.sbuf;viewport.offset=view_offset;viewport.size=4*sizeof(float);
    auto alpha=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
    alpha.binding=7;alpha.textureView=retained;
    const At1VkDescriptorSetEntry entries[]{setup,viewport,alpha};
    return make_group(g_gpu.ctx->device,g_gpu.fork_alpha_layout,entries);
}

std::shared_ptr<WorldUvResident> resident_world_uv_words(std::array<std::uint32_t,2> words,bool source_visible) {
    auto result=source_visible ? world_uv_releases.make<WorldUvResident>() : std::make_shared<WorldUvResident>();
    result->device=LV.ctx.device;
    auto &entry=world_uv_literals[words];
    result->number=entry.lock();
    if(!result->number) {
        auto number=std::make_shared<WorldUvNumber>();
        number->value=own_world_uv_slice(world_uv_constants.upload(LV.ctx.device,
            {words[0],words[1],0,0}));
        result->number=number;entry=number;
        // Only live numeric leases are interned. Retire a few dead keys
        // per new value without scanning a changing scene every frame.
        for(unsigned i=0;i<8 && !world_uv_literals.empty();++i) {
            auto old=world_uv_literals.upper_bound(world_uv_literal_cursor);
            if(old==world_uv_literals.end())old=world_uv_literals.begin();
            world_uv_literal_cursor=old->first;
            if(old->second.expired())world_uv_literals.erase(old);
        }
    }
    result->value=result->number->value;result->arena=result->number->arena;
    return result;
}

std::shared_ptr<WorldUvResident> materialize_world_uv(At1VkEncoder encoder,
        const scene_source::WorldUvExpression &expression,WorldModelUniform program,
        const scene_source::Matrix &model,const std::shared_ptr<const WorldUvResident> &dependency,
        const std::function<void()> &before_compute) {
    auto result=std::make_shared<WorldUvResident>();
    result->device=LV.ctx.device;
    if(!expression.geometry || !expression.program || !expression.geometry->count ||
       expression.vertex>=expression.geometry->count || expression.geometry->count>expression.geometry->vertex_extent())
        throw std::runtime_error("Native UV value has an invalid authored vertex");
    scene_source::WorldDraw object;
    object.geometry=expression.geometry;object.program=expression.program;
    // A full source list may contain a non-raster tail. It owns a separate
    // lease while sharing the same real allocation address for retirement.
    const auto key=SceneWork::WorldResourceKey{expression.lifetime,
        expression.resource^0x0080000000000000ull,expression.geometry->variant};
    const auto resident=LV.world_resources.get(key,object.geometry,[&] { return resident_mesh(object.geometry); },
        [](const auto &prior,const auto &next){return prior.equivalent_ordered_vertices(next);});
    const auto &mesh=*resident;
    const auto prefix=program.info[0]==5 ? mesh.skin_at(*object.geometry) : nullptr;
    // This value can be observed without any raster draw. Admit its exact
    // selected normal history, independently of the cached base vertices.
    WorldGeometryReads geometry_reads(encoder);
    mesh.admit(LV.ctx.device,encoder,false);
    if(prefix)prefix->admit(LV.ctx.device,encoder);
    const bool uses_prefix=prefix && prefix->present();
    WorldUniform state{};state.model=model;state.source_count=mesh.source_count;
    if(uses_prefix)state.floor_info[2]=prefix->first_vec4;
    state.floor_info[3]=mesh.local_words;
    state.xy_kind[2]=float(1u|(uses_prefix ? 2u : 0u));
    program.info[2]=program.info[3]=0;
    if(dependency) {
        program.info[2]=unsigned(dependency->value.slice.offset/16);
        program.info[3]=0x80000000u|program.info[2];program.eye[3]=0;
    }
    if (before_compute) before_compute();
    const auto pose=upload_world_parameters(state);
    const auto parameters=upload_world_model(program);
    // Alternating arenas keep input and output storage bindings disjoint,
    // including several dependencies encoded before a queue submission.
    result->arena=dependency ? 1u-dependency->arena : 0u;
    result->value=own_world_uv_slice(world_uv_values[result->arena].reserve(LV.ctx.device));
    const auto operation=world_uv_operations.upload(LV.ctx.device,
        {expression.vertex,unsigned(expression.kind),unsigned(result->value.slice.offset/16),0});

    if(!mesh.uv_bindings)mesh.uv_bindings=std::make_shared<SceneBindings>();
    SceneBindingKey input{};input.arena=mesh.storage.get();input.view=pose.slice.buffer;
    input.program=parameters.slice.buffer;
    input.uv_left=dependency ? dependency->value.slice.buffer : LV.dummy_buf;
    input.uv_right=uses_prefix ? prefix->storage.get() : LV.dummy_buf;
    bool hit=false;
    const auto inputs=mesh.uv_bindings->get(input,[&] {
        std::array<At1VkDescriptorSetEntry,5> entries{};
        constexpr std::array ids{1u,2u,9u,10u,11u};
        for(unsigned i=0;i<entries.size();++i) {entries[i]=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entries[i].binding=ids[i];entries[i].size=AT1_VK_WHOLE_SIZE;}
        entries[0].buffer=input.arena;entries[1].buffer=input.view;entries[1].size=sizeof(WorldUniform);
        entries[2].buffer=input.program;entries[2].size=sizeof(WorldModelUniform);
        entries[3].buffer=input.uv_left;entries[4].buffer=input.uv_right;
        return make_group(LV.ctx.device,g_gpu.world_uv_inputs,entries);
    },hit);
    if(!world_uv_output_bindings)world_uv_output_bindings=std::make_unique<SceneBindings>();
    SceneBindingKey output{};output.arena=result->value.slice.buffer;output.view=operation.buffer;
    const auto outputs=world_uv_output_bindings->get(output,[&] {
        At1VkDescriptorSetEntry entries[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        entries[0].binding=0;entries[0].buffer=output.arena;entries[0].size=AT1_VK_WHOLE_SIZE;
        entries[1].binding=1;entries[1].buffer=output.view;entries[1].size=16;
        return make_group(LV.ctx.device,g_gpu.world_uv_outputs,entries);
    },hit);
    At1VkComputeDispatch dispatch{};
    dispatch.pipeline=g_gpu.world_uv_pipeline;
    const std::array offsets{unsigned(pose.slice.offset),unsigned(parameters.slice.offset)};
    const auto operation_offset=unsigned(operation.offset);
    dispatch.sets[0]={inputs,offsets.size(),offsets.data()};
    dispatch.sets[1]={outputs,1,&operation_offset};
    dispatch.workgroups[0]=1;
    dispatch.workgroups[1]=1;
    dispatch.workgroups[2]=1;
    const At1VkComputeUse uses[]{
        {.buffer=input.arena}, {.buffer=input.view}, {.buffer=input.program},
        {.buffer=input.uv_left}, {.buffer=input.uv_right}, {.buffer=output.view},
        {.buffer=output.arena,.writable=true}};
    at1VkEncoderDispatch(encoder,&dispatch,1,uses,std::size(uses));
    geometry_reads.finish();
    auto number=std::make_shared<WorldUvNumber>();number->value=result->value;number->arena=result->arena;
    result->number=number;
    return result;
}

std::shared_ptr<const WorldUvResident> resolve_world_uv_value(const std::shared_ptr<scene_source::WorldUvValue> &value) {
    if(!value)return {};
    const auto existing=[](const scene_source::WorldUvValue &source) {
        auto resident=std::dynamic_pointer_cast<const WorldUvResident>(source.resident());
        if(resident && resident->device!=LV.ctx.device)throw std::runtime_error("Native UV value belongs to a retired device");
        return resident;
    };
    if(auto resident=existing(*value))return resident;
    const auto require_source=[](const scene_source::WorldUvValue &source) {
        auto expression=source.source_snapshot();
        if(!expression)throw std::runtime_error("Native UV value has no source or resident lease");
        return expression;
    };
    const auto dependency=[](const scene_source::WorldUvExpression &expression) {
        return expression.program ? expression.program->uv : nullptr;
    };
    const auto publish=[](const std::shared_ptr<scene_source::WorldUvValue> &source,
                          const std::shared_ptr<const scene_source::WorldUvExpression> &expression) {
        auto result=resident_world_uv_words(scene_source::world_uv_words(source).value(),true);
        // Same-frame producers can move with the sample's camera. An older
        // producer supplies its exact authored endpoint.
        if(expression->frame==source->frame &&
           (expression->kind!=scene_source::WorldUvExpression::Kind::constant || expression->literal_animation))
            result->sampled_source=expression;
        source->publish_resident(result);
        return result;
    };

    const auto expression=require_source(*value);
    // Pin outstanding operands before retiring source leases. Publishing
    // oldest first keeps each render binding available to later samples.
    struct Pending {
        std::shared_ptr<scene_source::WorldUvValue> value;
        std::shared_ptr<const scene_source::WorldUvExpression> expression;
    };
    std::vector<Pending> pending;
    for(auto at=dependency(*expression);at && !existing(*at);) {
        auto source=require_source(*at);
        auto next=dependency(*source);
        pending.push_back({std::move(at),std::move(source)});
        at=std::move(next);
    }
    while(!pending.empty()) {
        const auto &entry=pending.back();
        publish(entry.value,entry.expression);
        pending.pop_back();
    }
    return publish(value,expression);
}

std::shared_ptr<const WorldUvResident> retained_world_uv_value(
        const std::shared_ptr<scene_source::WorldUvValue> &value) {
    if(!value)return {};
    const auto resident=std::dynamic_pointer_cast<const WorldUvResident>(value->resident());
    if(!resident || resident->device!=LV.ctx.device)
        throw std::runtime_error("Authored UV value has no resident resource lease");
    return resident;
}

std::shared_ptr<const WorldUvResident> sample_world_uv_value(At1VkEncoder encoder,
        const std::shared_ptr<scene_source::WorldUvValue> &value,std::int64_t time_ns,
        WorldUvSamples &samples,const std::function<void()> &before_compute) {
    auto current=resolve_world_uv_value(value);
    struct Pending {
        std::shared_ptr<const WorldUvResident> source,dependency;
        scene_source::Matrix model;
        WorldModelUniform program;
    };
    std::vector<Pending> pending;
    std::shared_ptr<const WorldUvResident> sampled;
    for(;;) {
        if(!current || !current->sampled_source) {sampled=current;break;}
        if(auto prior=samples.find(current);prior!=samples.end()) {sampled=prior->second;break;}
        const auto &expression=*current->sampled_source;
        if(expression.kind==scene_source::WorldUvExpression::Kind::constant) {
            sampled=current;
            if(expression.literal_animation) {
                const auto literal=visual_state::sample_uv_literal(expression.literal_animation,time_ns);
                if(literal!=expression.literal)sampled=resident_world_uv_words(literal);
            }
            samples.emplace(current,sampled);
            break;
        }
        // Preserve the original top-down pose sampling order, then emit
        // compute from the oldest dependency to the newest consumer.
        scene_source::WorldSample pose;
        pose.model=expression.model_matrix();pose.camera=expression.camera;
        visual_state::evaluate_into(pose,expression,{0,time_ns});
        auto program=world_model_uniform({expression,pose});
        auto dependency=expression.program ? retained_world_uv_value(expression.program->uv) : nullptr;
        pending.push_back({std::move(current),dependency,pose.model,std::move(program)});
        current=std::move(dependency);
    }
    while(!pending.empty()) {
        const auto &next=pending.back();
        const auto &expression=*next.source->sampled_source;
        auto result=next.source;
        if(next.model!=expression.model_matrix() || next.program!=world_model_uniform({expression,expression.camera}) || sampled!=next.dependency)
            result=materialize_world_uv(encoder,expression,next.program,next.model,sampled,before_compute);
        samples.emplace(next.source,result);
        sampled=std::move(result);
        pending.pop_back();
    }
    return sampled;
}

RasterPipelines prepare_raster_pipelines(const Look &look,WorldPath path) {
    return {
        pipeline_for(look,false,path),
        look.two_pass ? pipeline_for(look,true,path) : nullptr,
    };
}
} // namespace live
} // namespace ps2::renderer::gpu::hw
