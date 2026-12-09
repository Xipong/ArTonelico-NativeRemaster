#include "at1_world_uv_endpoint.hpp"
#include <sstream>
#include <thread>

void world_uv_endpoint_parity(At1VkDevice device) {
    using namespace ps2::scene_source;
    using namespace ps2::renderer::gpu::hw;
    using namespace ps2::renderer::gpu::hw::live;
    using Kind=WorldUvExpression::Kind;
    using Words=std::array<std::uint32_t,2>;
    const Matrix model{{{1.125f,.25f,-.125f,0},{-.375f,.875f,.5f,0},
        {.125f,-.25f,1.5f,0},{3.25f,-6.5f,5.f,1}}};
    const Matrix normal{{{.75f,.125f,.0625f,0},{-.125f,.875f,.1875f,0},
        {.25f,-.125f,1.f,0},{0,0,0,1}}};
    struct HeldJoint final : WorldJointPose {
        JointMatrices pose;
        HeldJoint(const Matrix &model,const Matrix &normal):pose{model,normal} {}
        const JointMatrices &matrices() const override {return pose;}
    };
    const auto joint=std::make_shared<const HeldJoint>(model,normal);
    auto mesh=std::make_shared<WorldGeometry>();mesh->revision=1;mesh->count=2;mesh->topology=WorldTopology::points;
    for(unsigned i=0;i<mesh->count;++i) {
        auto &v=mesh->vertices[i];
        v.local={1.1875f,-2.3125f,3.75f,.25f};
        v.normal={.25f,.75f,-.5f,.125f};v.uv={.875f,-.625f};v.q=.1875f;v.uv_w=.0625f;
        v.extra={217.5f,-2.75f,127.f,128.f};
    }
    mesh->normal_plan=WorldNormalPrefixPlan::explicit_rows({{}, {.5625f,{.125f,-.25f,.0625f,.3125f}}});
    WorldModelState settings;
    settings.camera={{{1.25f,.375f,0,0},{-.5f,.75f,0,0},{.125f,.0625f,1,0},{2.5f,-1.75f,1,2}}};
    settings.normal=normal;settings.eye={1.375f,2.125f,7.f,0};settings.color={.6875f,1.25f,.5625f,1};
    settings.lights={{{.875f,.125f,-.625f,0},{.375f,.75f,.25f,0},{-.125f,.375f,.875f,0}}};
    settings.light_color={{{.8125f,.5f,.75f,0},{.125f,.625f,.25f,0},{.625f,.1875f,.5f,0},{.25f,.0625f,.125f,0}}};
    settings.coefficients={{{60,21,50,128},{13,46,79,2.5f},{7,11,13,0},{9,11,10,0}}};
    auto skin=std::make_shared<WorldSkin>();
    settings.skin=skin;
    for(unsigned joint=0;joint<4;++joint) {
        auto &blend=skin->matrices[joint];blend=normal;
        blend[0][0]+=.375f*joint;blend[1][1]-=.25f*joint;
        blend[3]={-.5f*joint,.75f*joint,.25f*joint,1};
    }

    // A source endpoint on its own must complete before requesting an encoder
    // or a GPU credit. Use the same planner and recorder as a source turn.
    {
        auto expression=std::make_shared<WorldUvExpression>();
        expression->kind=Kind::anchor;expression->model=model;expression->geometry=mesh;
        expression->program=std::make_shared<WorldModelState>(settings);
        auto value=std::make_shared<WorldUvValue>(expression);
        scene_world_uv_prepare(value);
        // A stopped graphics consumer can next receive a value whose entire
        // authored dependency chain is still waiting for its render binding.
        std::vector<std::shared_ptr<WorldUvValue>> pending;
        pending.reserve(8192);
        for(unsigned i=0;i<8192;++i) {
            auto source=std::make_shared<WorldUvExpression>();
            source->literal={i%32,~(i%32)};
            auto program=std::make_shared<WorldModelState>();
            program->uv=pending.empty() ? value : pending.back();
            source->program=std::move(program);
            pending.push_back(std::make_shared<WorldUvValue>(std::move(source)));
        }
        scene_world_uv_prepare(pending.back());
        scene_prepare();
        if(!scene_plan_until(~0u,{},std::chrono::steady_clock::time_point::max()) || scene_needs_encoder())
            throw std::runtime_error("An isolated World UV endpoint requested a GPU encoder");
        if(!scene_encode(nullptr,~0u) || scene_encoded_work() || !value->resident() ||
           value->endpoint()!=world_uv_endpoint(*expression,{}))
            throw std::runtime_error("World UV endpoint failed to publish without a GPU submission");
        for(unsigned i=0;i<pending.size();++i)
            if(!pending[i]->resident() || pending[i]->source_snapshot() || pending[i]->endpoint()!=Words{i%32,~(i%32)})
                throw std::runtime_error("World UV backlog lost a binding or exact endpoint");
        scene_submitted();
    }

    // Retaining a numeric source value in EE must not transfer its Vulkan
    // destruction to EE. The numeric lease dies only at graphics retirement.
    {
        auto expression=std::make_shared<WorldUvExpression>();
        expression->literal={0x13572468u,0xabcdef01u};
        auto value=std::make_shared<WorldUvValue>(expression);
        auto resident=resolve_world_uv_value(value);
        std::weak_ptr<const WorldUvNumber> number=resident->number;
        resident.reset();
        std::thread ee([value=std::move(value)]() mutable {value.reset();});
        ee.join();
        if(number.expired())throw std::runtime_error("EE released the resident UV allocation");
        retire_world_uv_releases();
        if(!number.expired())throw std::runtime_error("UV allocation did not retire on graphics");
    }

    // Exercise both iterative graphics consumers with a source chain longer
    // than a normal authored part. Unchanged samples need no GPU compute.
    {
        constexpr unsigned depth=4096;
        std::vector<std::shared_ptr<WorldUvValue>> chain;
        std::vector<Words> expected;
        chain.reserve(depth);expected.reserve(depth);
        for(unsigned i=0;i<depth;++i) {
            auto expression=std::make_shared<WorldUvExpression>();
            expression->frame=9;
            if(i) {
                auto p=std::make_shared<WorldModelState>(settings);
                p->program=8;p->uv=chain.back();
                expression->kind=Kind::stq;expression->geometry=mesh;expression->model=model;
                expression->program=std::move(p);
            } else expression->literal={0x3e800000u,0x3e000000u};
            expected.push_back(world_uv_endpoint(*expression,i ? std::optional(expected.back()) : std::nullopt));
            chain.push_back(std::make_shared<WorldUvValue>(std::move(expression),9));
        }
        const auto last=resolve_world_uv_value(chain.back());
        WorldUvSamples samples;
        const auto sampled=sample_world_uv_value(nullptr,chain.back(),0,samples,
            []{throw std::runtime_error("Unchanged UV chain requested compute");});
        if(last!=sampled || samples.size()!=depth-1)
            throw std::runtime_error("Long UV chain lost its resident sample");
        for(unsigned i=0;i<depth;++i) {
            if(!chain[i]->resident() || chain[i]->source_snapshot() || chain[i]->endpoint()!=expected[i])
                throw std::runtime_error("Long UV chain changed an authored predecessor");
        }
        samples.clear();chain.clear();
    }
    retire_world_uv_releases();

    if(!g_gpu.world_uv_pipeline || !g_gpu.world_uv_inputs || !g_gpu.world_uv_outputs)
        throw std::runtime_error("Vulkan UV shader and layouts are unavailable");
    std::fputs("[uv-endpoints] preparing shader inputs\n",stderr);
    // Give each authored value independent GPU storage. This oracle exercises
    // the actual shader without relying on the renderer's sampled-scene cache.
    const auto buffer=[&](At1VkBufferUsage usage,std::size_t bytes,const void *initial=nullptr) {
        auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        desc.size=bytes;desc.usage=usage;desc.memory=initial ? At1VkMemory_Upload : At1VkMemory_Device;
        SceneBuffer result(at1VkDeviceCreateBuffer(device,&desc),at1VkBufferRelease);
        if(!result)throw std::runtime_error("Cannot allocate Vulkan UV input");
        if(initial) {
            auto *mapped=at1VkBufferHostPointer(result.get());
            if(!mapped)throw std::runtime_error("Cannot map Vulkan UV input");
            std::memcpy(mapped,initial,bytes);
            if(!at1VkBufferFlush(result.get(),0,bytes))throw std::runtime_error("Cannot flush Vulkan UV input");
        }
        return result;
    };
    const auto group=[&](At1VkDescriptorSetLayout layout,
                         std::initializer_list<std::pair<unsigned,At1VkBuffer>> bindings) {
        std::vector<At1VkDescriptorSetEntry> entries;
        for(const auto &[id,handle]:bindings) {
            auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
            entry.binding=id;entry.buffer=handle;entry.size=at1VkBufferGetSize(handle);
            entries.push_back(entry);
        }
        auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        desc.layout=layout;desc.entryCount=entries.size();desc.entries=entries.data();
        using Set=std::unique_ptr<std::remove_pointer_t<At1VkDescriptorSet>,decltype(&at1VkDescriptorSetRelease)>;
        Set set(at1VkDeviceCreateDescriptorSet(device,&desc),at1VkDescriptorSetRelease);
        if(!set)throw std::runtime_error("Cannot bind Vulkan UV shader arguments");
        return set;
    };
    WorldMeshPack packed(*mesh);
    std::vector<std::uint32_t> words(packed.size());
    packed.pack(words);
    const auto geometry=buffer(At1VkBufferUsage_Storage,words.size()*sizeof(words[0]),words.data());
    const WorldSkinPrefixPack skin_prefix(*mesh,packed.traits.source_count);
    std::vector<std::uint32_t> skin_words(4u+skin_prefix.size());
    skin_prefix.pack(std::span(skin_words).subspan(4));
    const auto normal_prefix=buffer(At1VkBufferUsage_Storage,skin_words.size()*sizeof(skin_words[0]),skin_words.data());
    WorldUniform view{};
    view.model=model;view.source_count=packed.traits.source_count;view.xy_kind[2]=1u|2u;
    view.floor_info[2]=1u; // The prefix commonly follows a mesh in a shared page.
    const auto pose=buffer(At1VkBufferUsage_Uniform,sizeof(view),&view);
    const std::array<unsigned,4> zero{};
    const auto empty=buffer(At1VkBufferUsage_Storage,sizeof(zero),zero.data());
    constexpr unsigned count=12*4*2+2;
    auto descriptor=AT1_VK_BUFFER_DESCRIPTOR_INIT;
    descriptor.size=count*sizeof(Words);descriptor.usage=At1VkBufferUsage_CopyDst;descriptor.memory=At1VkMemory_Readback;
    const SceneBuffer readback(at1VkDeviceCreateBuffer(device,&descriptor),at1VkBufferRelease);
    using Encoder=std::unique_ptr<std::remove_pointer_t<At1VkEncoder>,decltype(&at1VkEncoderRelease)>;
    Encoder encoder(at1VkBeginEncoding(device),at1VkEncoderRelease);
    if(!encoder || !readback)throw std::runtime_error("Cannot allocate Vulkan UV parity fixture");
    struct Case {
        unsigned program,vertex;
        Kind kind;
        Words cpu;
        SceneBuffer shader;
    };
    std::vector<Case> cases;
    const auto append=[&](unsigned program,Kind kind,unsigned vertex,const Case *dependency=nullptr) {
        auto p=std::make_shared<WorldModelState>(settings);p->program=program;
        WorldUvExpression expression;expression.kind=kind;expression.vertex=vertex;
        expression.geometry=mesh;expression.program=p;expression.model=model;expression.lifetime=1;expression.resource=0x70000001;
        // The second vertex of every program is authored by a hierarchy.
        // Its literal slots are deliberately empty. The shader receives the
        // same exact pose as the first vertex and the CPU endpoint follows it.
        if(vertex==1){p->joint=joint;p->normal={};expression.model={};}
        WorldDraw object;object.program=p;
        auto uniforms=world_model_uniform(object);
        if(uniforms.normal!=normal)throw std::runtime_error("UV shader received the wrong joint normals");
        if(dependency) {uniforms.info[3]=0x80000000u;uniforms.eye[3]=0.f;}
        const auto parameters=buffer(At1VkBufferUsage_Uniform,sizeof(uniforms),&uniforms);
        const auto input=dependency ? dependency->shader : empty;
        const auto inputs=group(g_gpu.world_uv_inputs,{{1,geometry.get()},{2,pose.get()},{9,parameters.get()},
            {10,input.get()},{11,normal_prefix.get()}});
        const std::array<unsigned,4> operation{vertex,unsigned(kind),0,0};
        const auto selector=buffer(At1VkBufferUsage_Uniform,sizeof(operation),operation.data());
        const auto shader=buffer(At1VkBufferUsage_Storage|At1VkBufferUsage_CopySrc,16);
        const auto outputs=group(g_gpu.world_uv_outputs,{{0,shader.get()},{1,selector.get()}});
        const unsigned offsets[2]{};
        At1VkComputeDispatch dispatch{};
        dispatch.pipeline=g_gpu.world_uv_pipeline;
        dispatch.sets[0]={inputs.get(),2,offsets};dispatch.sets[1]={outputs.get(),1,offsets};
        dispatch.workgroups[0]=dispatch.workgroups[1]=dispatch.workgroups[2]=1;
        const At1VkComputeUse uses[]{{.buffer=geometry.get()},{.buffer=pose.get()},{.buffer=parameters.get()},
            {.buffer=input.get()},{.buffer=normal_prefix.get()},{.buffer=selector.get()},{.buffer=shader.get(),.writable=true}};
        at1VkEncoderDispatch(encoder.get(),&dispatch,1,uses,std::size(uses));
        at1VkEncoderCopyBufferToBuffer(encoder.get(),shader.get(),0,readback.get(),cases.size()*sizeof(Words),sizeof(Words));
        const auto expected=world_uv_endpoint(expression,dependency ? std::optional(dependency->cpu) : std::nullopt);
        cases.push_back({program,vertex,kind,expected,shader});
    };
    for(unsigned program=0;program<12;++program)
        for(unsigned vertex=0;vertex<mesh->count;++vertex)
            for(auto kind:{Kind::stq,Kind::color,Kind::position,Kind::anchor})append(program,kind,vertex);
    // Program 6 yields raw signed FTOI color words. The recursive program-8
    // computation consumes those words as UV floats, then consumes its own result.
    append(8,Kind::stq,0,&cases[6*8+1]);
    append(8,Kind::stq,0,&cases.back());
    std::fputs("[uv-endpoints] recorded 98 cases, submitting\n",stderr);
    const auto command=at1VkEncoderFinish(encoder.get());
    if(!command)throw std::runtime_error("Cannot finish Vulkan UV parity fixture");
    const auto receipt=at1VkSubmit(device,1,&command);
    at1VkCommandBufferRelease(command);
    if(!receipt || !at1VkDevicePoll(device,true,&receipt) || !at1VkBufferInvalidate(readback.get(),0,descriptor.size))
        throw std::runtime_error("Cannot read Vulkan UV parity fixture");
    std::fputs("[uv-endpoints] submission complete, comparing mapped words\n",stderr);
    const auto *data=static_cast<const std::byte *>(at1VkBufferHostPointer(readback.get()));
    if(!data || cases.size()!=count)throw std::runtime_error("Incomplete Vulkan UV parity fixture");
    for(unsigned i=0;i<count;++i) {
        Words gpu;std::memcpy(gpu.data(),data+i*sizeof(Words),sizeof(Words));
        const auto &c=cases[i];
        if(c.cpu!=gpu) {
            std::ostringstream reason;
            reason<<"UV endpoint "<<i<<" (program "<<c.program<<", kind "<<unsigned(c.kind)<<", vertex "<<c.vertex
                <<") CPU "<<std::hex<<c.cpu[0]<<' '<<c.cpu[1]<<" / Vulkan "<<gpu[0]<<' '<<gpu[1];
            throw std::runtime_error(reason.str());
        }
    }
    std::puts("All 98 authored UV endpoint pairs match world_uv.comp bit for bit.");
}
