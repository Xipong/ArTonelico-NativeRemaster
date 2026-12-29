// Production prepared rows, real mapped upload pages and independent Model
// pixels. This ownership oracle is separate from the identical A/B workload.
#define AT1_NATIVE_PC_ONLY
#define main material_fixture_main
#define __wrap_at1VkDeviceCreateBuffer prepared_fixture_create_buffer
#include AT1_BENCH_FIXTURE
#undef __wrap_at1VkDeviceCreateBuffer
#undef main

namespace {
struct VertexWork {
    std::uint64_t allocations{},allocated_bytes{},seals{},sealed_bytes{};
};
VertexWork vertex_work;
bool refuse_vertex_seal{};
}
extern "C" At1VkBuffer __wrap_at1VkDeviceCreateBuffer(At1VkDevice device,const At1VkBufferDescriptor *desc) {
    const auto buffer=prepared_fixture_create_buffer(device,desc);
    if(buffer && desc && desc->memory==At1VkMemory_Upload && desc->usage==At1VkBufferUsage_Vertex) {
        ++vertex_work.allocations;vertex_work.allocated_bytes+=desc->size;
    }
    return buffer;
}
extern "C" At1VkBool __real_at1VkEncoderSealUpload(At1VkEncoder,At1VkBuffer,std::uint64_t);
extern "C" At1VkBool __wrap_at1VkEncoderSealUpload(At1VkEncoder encoder,At1VkBuffer buffer,std::uint64_t bytes) {
    const bool vertex=at1VkBufferGetUsage(buffer)==At1VkBufferUsage_Vertex;
    if(vertex && std::exchange(refuse_vertex_seal,false))return false;
    const auto sealed=__real_at1VkEncoderSealUpload(encoder,buffer,bytes);
    if(vertex && sealed) {++vertex_work.seals;vertex_work.sealed_bytes+=bytes;}
    return sealed;
}

int main() try {
    using namespace ps2;
    using namespace ps2::renderer;
    using namespace ps2::renderer::gpu;
    using namespace hw;
    using namespace hw::pc_material_test;
    constexpr unsigned width=hw::pc_material_test::width,height=hw::pc_material_test::height;
    struct RendererLifetime {~RendererLifetime(){gpu::shutdown();}} renderer;
    need(init(nullptr),"initialize prepared vertex ownership fixture");
    need(g_gpu.paired_vertex_layout && g_gpu.map_ordered_local,"prepared vertex path is available");
    initialize(PSMCT24,width,height,PSMZ16);
    auto target=make_gen(width,height,width,height),reference=make_gen(width,height,width,height);
    constexpr auto image=at1_tim2_transfer::kNativeSourceBit|0x505245504152ull;
    std::array<std::uint8_t,128*128> indices{};
    std::array<unsigned,256> palette{};
    for(unsigned i=0;i<indices.size();++i)indices[i]=(11*(i%128)+19*(i/128))&255u;
    for(unsigned i=0;i<palette.size();++i)palette[i]=((96u+i%33u)<<24)|(i*0x010103u&0xffffffu);
    gpu::publish_image({{image,0,0},128,128,PSMT8,indices});
    gpu::publish_image({{image+1,0,0},256,1,PSMCT32,
        {reinterpret_cast<const std::uint8_t *>(palette.data()),sizeof palette}});
    auto item=recipe(Layer{},PSMCT24,0x505245,PSMZ16);
    item.source.prim|=16u;item.state.prim=item.source.prim;
    item.source.image_source={image,0,0};
    item.source.palette_source={{image+1,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
    auto &ctx=item.state.ctx[0];
    ctx.tex0=(1ull<<14)|(std::uint64_t(PSMT8)<<20)|(7ull<<26)|(7ull<<30)|(1ull<<34);
    ctx.tex1=(1u<<5)|(1u<<6);ctx.clamp=0;
    auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
    for(unsigned i=0;i<mesh->count;++i)mesh->vertices[i].extra={128,128,128,128};
    item.source.geometry=mesh;
    auto model=std::make_shared<scene_source::WorldModelState>();
    model->program=6;model->camera=model->normal=identity;model->clip={0,0,0,1000000};model->color={1,1,1,1};
    item.source.program=model;
    const auto node=queue(item);
    static_assert(sizeof(PairedWorldVertex)==32);
    constexpr auto row_bytes=6u*sizeof(PairedWorldVertex);
    const auto program=[&](unsigned phase,bool reference=false) {
        auto value=node->program_state();
        value.info[0]=reference ? 8u : 6u;
        value.camera[3][0]=float(phase)*.03125f;
        value.camera[3][1]=float(phase%5)*.046875f;
        return value;
    };
    const auto record=[&](const WorldInstance &value,unsigned phase,bool reference,At1VkEncoder encoder,
                          Gen &output,SceneRenderPass &pass,SceneBindings &bindings,VisualWorldUploads &uploads) {
        const auto &author=value.source.object;
        need(record_world_instance(encoder,pass,bindings,value,{author,author,author.source.camera},output,
            output.color,output.depth,false,program(phase,reference),uploads),"record prepared vertex workload");
    };
    const auto same=[](const Pixels &a,const Pixels &b) {
        return a.color==b.color && a.exact==b.exact &&
            std::ranges::equal(std::as_bytes(std::span(a.depth)),std::as_bytes(std::span(b.depth)));
    };
    const auto paint=[&](const WorldInstance &value,unsigned phase,bool general,unsigned repetitions=1) {
        const auto encoder=at1VkBeginEncoding(g_device);
        auto &output=general ? *reference : *target;
        clear(encoder,output);
        SceneRenderPass pass;SceneBindings bindings;VisualWorldUploads uploads(g_device,encoder,0);
        const auto draws=prepared_vertex_draws;
        measure_world=true;
        for(unsigned i=0;i<repetitions;++i)record(value,phase,general,encoder,output,pass,bindings,uploads);
        need(pass.finish() && uploads.finish(),"seal prepared vertex workload");
        measure_world=false;
        const auto bytes=uploads.vertices.copy_bytes();
        if(bytes)need(prepared_vertex_draws[0]>draws[0],"uploaded rows reach the prepared vertex raster path");
        auto pixels=read_exact_planes(encoder,output);
        return std::pair{std::move(pixels),bytes};
    };
    const auto verify=[&](const WorldInstance &value,unsigned phase,const char *label,unsigned repetitions=1) {
        const auto before=vertex_work;
        auto result=paint(value,phase,false,repetitions);
        const auto measured=vertex_work;
        const auto expected=paint(value,phase,true).first;
        need(same(result.first,expected),"prepared residency preserves exact RGBA8/R32/D32");
        need(std::ranges::count(result.first.color,background)<std::ptrdiff_t(width*height-16),
             "prepared residency comparison paints visible pixels");
        const auto usage=prepared_world_vertices().usage();
        need(usage.cpu_bytes+usage.resident_bytes+usage.run_bytes<=32ull<<20,"CPU rows and immutable GPU pages share one 32 MiB budget");
        std::printf("PREPARED_VERTICES case=%s copied_bytes=%llu seals=%llu sealed_bytes=%llu allocations=%llu allocated_bytes=%llu cpu_bytes=%llu resident_bytes=%llu run_bytes=%llu resident_pages=%llu\n",
            label,static_cast<unsigned long long>(result.second),
            static_cast<unsigned long long>(measured.seals-before.seals),
            static_cast<unsigned long long>(measured.sealed_bytes-before.sealed_bytes),
            static_cast<unsigned long long>(measured.allocations-before.allocations),
            static_cast<unsigned long long>(measured.allocated_bytes-before.allocated_bytes),
            static_cast<unsigned long long>(usage.cpu_bytes),static_cast<unsigned long long>(usage.resident_bytes),
            static_cast<unsigned long long>(usage.run_bytes),static_cast<unsigned long long>(usage.resident_pages));
        return result;
    };
    need(verify(*node,0,"first").second==0,"first observation uses resident GPU geometry without prepared rows");
    need(verify(*node,0,"recurring").second==row_bytes,"a recurring observation prepares each row once");
    need(verify(*node,0,"held").second==0,"another output uses the immutable published page");
    need(prepared_world_vertices().usage().cpu_bytes>=row_bytes,
         "immutable CPU rows remain available to a new ordered composition");

    // Camera motion no longer makes a new row recipe. Give each independent
    // reservation its own resident mesh, with visible differences on reuse.
    const auto distinct_mesh=[&](unsigned id) {
        auto member=item;
        member.source.instance=member.source.resource=0x505200u+id;
        auto geometry=std::make_shared<scene_source::WorldGeometry>(*mesh);
        for(auto &v:geometry->vertices)v.local[0]+=float(id%7);
        member.source.geometry=geometry;
        auto instance=queue(member);
        paint(*instance,0,true); // publish its material and resident geometry
        return instance;
    };
    const auto a=distinct_mesh(1),b=distinct_mesh(2),duplicate=distinct_mesh(3);

    // A cold B reservation overwrites the writable page from cold A. A's
    // CPU cache hit must not read B through a stale same-address receipt.
    need(verify(*a,1,"cycle-a-first").second==0,"a new mesh stays on the resident GPU route");
    need(verify(*a,1,"cycle-a-recurring").second==row_bytes,"recurring mesh has new prepared rows");
    need(verify(*b,2,"cycle-b-first").second==0,"another new mesh stays on the resident GPU route");
    need(verify(*b,2,"cycle-b-recurring").second==row_bytes,"another recurring mesh fills the writable page");
    need(verify(*a,1,"cycle-a-return").second==row_bytes,"a replaced reservation is rebuilt and promoted");
    need(verify(*a,1,"cycle-a-held").second==0,"the repeated mesh now owns its GPU representation");
    const auto before_duplicate=prepared_world_vertices().usage().promotions;
    need(verify(*duplicate,3,"same-encoder-duplicate",2).second==0,
         "same-encoder duplicates do not admit speculative CPU preparation");
    need(verify(*duplicate,3,"recurring-duplicate",2).second==2*row_bytes,
         "a duplicate object remains twice in one contiguous ordered run");
    need(prepared_world_vertices().usage().promotions==before_duplicate,
         "duplicate rows in a new run do not prove cross-recording recurrence");

    // These known opaque, full-image indexed materials are filtered by the
    // production recorder. The ownership oracle must prepare the exact same
    // descriptor and AF bit: otherwise its cancelled recording and the
    // subsequent production draw exercise different CPU row keys.
    const auto prepare_rows=[&](VisualWorldUploads &uploads,const WorldInstance &value) {
        const auto &material=*value.material;
        const bool filtered=native_texture_decoder.mip_filtering();
        need(filtered ? bool(material.mip_buffer) : bool(material.buffer),
             "production has published the fixture's selected material variant");
        return uploads.prepare_vertices(value,
            filtered ? material.mip_words : material.setup_words,material.setup.data(),false,filtered);
    };
    const auto observe=[&](const WorldInstance &value) {
        const auto encoder=at1VkBeginEncoding(g_device);
        {
            VisualWorldUploads uploads(g_device,encoder,0);
            (void)prepare_rows(uploads,value);
        }
        at1VkEncoderRelease(encoder);
    };
    const auto prepare=[&](const WorldInstance &value,bool seal,bool repeated,bool fail=false,bool admit=true) {
        if(admit)observe(value);
        const auto encoder=at1VkBeginEncoding(g_device);
        {
            VisualWorldUploads uploads(g_device,encoder,0);
            const auto before=vertex_work;
            const auto rows=prepare_rows(uploads,value);
            need(vertex_work.allocations==before.allocations && vertex_work.seals==before.seals &&
                 uploads.vertices.copy_bytes()==0,"a CPU row lease does not allocate, copy or publish a GPU page");
            if(!admit) {
                need(!rows && !prepare_rows(uploads,value),
                     "one-use observations and their same-encoder repeats keep the GPU geometry path");
                need(uploads.finish(),"finish an observation without speculative uploads");
                at1VkEncoderRelease(encoder);
                return;
            }
            need(rows && rows.rows->bytes()==row_bytes,"prepare the real immutable row recipe");
            const auto input=[&](std::size_t)->const PreparedWorldInput & {return rows;};
            const auto first=prepared_world_vertices().upload(1,input);
            need(first.buffer && first.size==row_bytes,"materialize one contiguous ordered run");
            if(repeated) {
                const auto second=prepared_world_vertices().upload(1,input);
                need(first.buffer==second.buffer && first.offset==second.offset && first.size==second.size,
                     "an encoder repeats its own run before publication");
            }
            if(seal) {
                refuse_vertex_seal=fail;
                need(uploads.finish()!=fail,"observe a refused or successful host publication");
                need(!refuse_vertex_seal,"consume the injected seal refusal");
            }
        }
        at1VkEncoderRelease(encoder); // deliberately never submitted
    };
    const auto unsealed=distinct_mesh(4);
    prepare(*unsealed,false,false);
    need(verify(*unsealed,4,"cancelled-unsealed").second==row_bytes,"cancelled unsealed bytes cannot supply a different encoder");
    const auto sealed=distinct_mesh(5);
    prepare(*sealed,true,true);
    need(verify(*sealed,5,"cancelled-sealed").second==0,"sealed host-written inputs survive encoder cancellation");
    const auto failed=distinct_mesh(6);
    prepare(*failed,true,true,true);
    need(verify(*failed,6,"seal-failure-retry").second==row_bytes,"a refused flush leaves no published cross-encoder receipt");

    // These recipes are never drawn. Vary real immutable mesh revisions
    // without publishing thousands of draws or allocating GPU geometry.
    const auto pressure_mesh=[&](unsigned revision) {
        auto geometry=std::make_shared<scene_source::WorldGeometry>(*mesh);
        geometry->revision=revision;
        geometry->vertices[0].local[2]+=float(revision);
        auto value=std::make_unique<WorldInstance>();
        value->material=node->material;
        value->mesh=hw::internal::resident_mesh(geometry);
        return value;
    };
    const auto before_one_use=prepared_world_vertices().usage();
    const auto one_use_allocations=vertex_work.allocations;
    for(unsigned i=0;i<12;++i)prepare(*pressure_mesh(200+i),true,true,false,false);
    const auto after_one_use=prepared_world_vertices().usage();
    need(after_one_use.promotions==before_one_use.promotions &&
         after_one_use.resident_pages==before_one_use.resident_pages,
         "same-encoder-only recurrence of new meshes does not retain pages");
    need(vertex_work.allocations==one_use_allocations && after_one_use.cpu_bytes==before_one_use.cpu_bytes,
         "one-use duplicate runs allocate neither expanded CPU rows nor upload pages");

    // Different source banks may each own a World recorder while sharing
    // one native encoder. They are one observation for retention admission.
    const auto before_banks=prepared_world_vertices().usage();
    const auto bank_allocations=vertex_work.allocations;
    std::vector<std::uint64_t> encoder_ids;
    for(unsigned revision=300;revision<312;++revision) {
        const auto member=pressure_mesh(revision);
        const auto encoder=at1VkBeginEncoding(g_device);
        const auto identity=at1VkEncoderGetRecordingId(encoder);
        need(identity && std::ranges::find(encoder_ids,identity)==encoder_ids.end(),
             "native recording identity survives cancellation and recycled handle addresses");
        encoder_ids.push_back(identity);
        for(unsigned bank=0;bank<2;++bank) {
            VisualWorldUploads uploads(g_device,encoder,0);
            need(uploads.vertices.recording()==identity,"both bank owners use the native encoder identity");
            const auto rows=prepare_rows(uploads,*member);
            need(!rows && uploads.finish() && uploads.vertices.copy_bytes()==0,
                 "same-encoder bank repetition does not prepare a one-use mesh");
        }
        at1VkEncoderRelease(encoder);
    }
    const auto after_banks=prepared_world_vertices().usage();
    need(after_banks.promotions==before_banks.promotions && after_banks.resident_pages==before_banks.resident_pages &&
         vertex_work.allocations==bank_allocations && after_banks.cpu_bytes==before_banks.cpu_bytes,
         "same-encoder bank recurrence does not retain one-use pages");
    std::printf("PREPARED_BANKS encoders=%zu banks_per_encoder=2 promotions=%llu allocations=%llu\n",encoder_ids.size(),
        static_cast<unsigned long long>(after_banks.promotions-before_banks.promotions),
        static_cast<unsigned long long>(vertex_work.allocations-bank_allocations));

    // Keep a queued draw and then an encoded draw alive while cache pressure
    // retires their page owner. The World pass and native encoder must retain
    // that exact buffer independently through their later fence/readback.
    const auto pressure=[&](unsigned start) {
        for(unsigned i=0;i<18;++i) {
            const auto member=pressure_mesh(start+i);
            prepare(*member,true,false);
            prepare(*member,true,false); // a different recording proves recurrence
        }
        const auto usage=prepared_world_vertices().usage();
        need(usage.cpu_bytes+usage.resident_bytes+usage.run_bytes<=32ull<<20,"page pressure remains within the actual allocation budget");
    };
    for(unsigned stage=0;stage<2;++stage) {
        const unsigned phase=80+stage;
        const auto reader=distinct_mesh(phase);
        observe(*reader);
        verify(*reader,phase,"reader-first");
        need(verify(*reader,phase,"reader-held").second==0,"reader has a resident immutable page");
        const auto &pages=LV.world_vertex_pages.resident;
        const auto newest=std::ranges::max_element(pages,{},&WorldVertexPages::Resident::used);
        const auto observed=newest->generation;
        const auto encoder=at1VkBeginEncoding(g_device);
        clear(encoder,*target);
        SceneRenderPass pass;SceneBindings bindings;VisualWorldUploads uploads(g_device,encoder,0);
        const auto lease=prepare_rows(uploads,*reader);
        record(*reader,phase,false,encoder,*target,pass,bindings,uploads);
        if(stage)need(pass.finish() && uploads.finish(),"publish native commands before cache retirement");
        const auto live_owners=stage ? 1l : 2l; // this observer and, before flush, pending_
        need(lease.rows.use_count()==live_owners+1,"CPU cache and live readers own the exact row lease");
        unsigned probes=0;
        {
            VisualWorldUploads cpu_pressure(g_device,encoder,0);
            while(lease.rows.use_count()>live_owners && probes<16384) {
                const auto next=pressure_mesh(1000+stage*16384+probes++);
                observe(*next);
                need(bool(prepare_rows(cpu_pressure,*next)),
                     "build pressure rows through the production recipe cache");
            }
        }
        need(lease.rows.use_count()==live_owners,"pressure evicts the CPU cache owner while retaining live row readers");
        pressure(100+stage*32);
        need(std::ranges::none_of(LV.world_vertex_pages.resident,[&](const auto &page){return page.generation==observed;}),
             "pressure actually evicts the queued reader's cache owner");
        if(!stage)need(pass.finish() && uploads.finish(),"queued World draw retains immutable CPU rows until native binding");
        need(uploads.vertices.copy_bytes()==(stage ? 0u : row_bytes),
             "cache retirement rebuilds a pending CPU run but never changes an encoded GPU range");
        const auto actual=read_exact_planes(encoder,*target);
        need(same(actual,paint(*reader,phase,true).first),"retired prepared page survives queued/native commands and fence");
        const auto usage=prepared_world_vertices().usage();
        std::printf("PREPARED_PRESSURE encoded=%u cpu_eviction_probes=%u copied_bytes=%llu cpu_bytes=%llu resident_bytes=%llu run_bytes=%llu\n",
            stage,probes,static_cast<unsigned long long>(uploads.vertices.copy_bytes()),
            static_cast<unsigned long long>(usage.cpu_bytes),static_cast<unsigned long long>(usage.resident_bytes),
            static_cast<unsigned long long>(usage.run_bytes));
    }

    auto changed=std::make_shared<scene_source::WorldGeometry>(*mesh);
    ++changed->revision;
    for(unsigned i=0;i<changed->count;++i)changed->vertices[i].local[0]+=2.f;
    item.source.geometry=changed;++item.source.frame;
    const auto newer=queue(item);
    const auto old_pixels=verify(*node,0,"retained-old-revision").first;
    const auto new_pixels=verify(*newer,0,"new-mesh-revision").first;
    need(old_pixels.color!=new_pixels.color,"changed geometry actually changes the rendered image");
    need(verify(*node,0,"old-revision-again").first==old_pixels,"a new source revision preserves its retained predecessor");
    // AB, BA and AA are distinct ordered byte sequences, including the
    // duplicate entry. Their visible overlap makes order observable in RGB.
    const std::array<const WorldInstance *,2> objects{node.get(),newer.get()};
    struct RosterResult {Pixels pixels;std::uint64_t copied;unsigned calls;};
    const auto roster=[&](const std::array<unsigned,2> &order,bool general) {
        const auto encoder=at1VkBeginEncoding(g_device);
        auto &output=general ? *reference : *target;
        clear(encoder,output);
        SceneRenderPass pass;SceneBindings bindings;VisualWorldUploads uploads(g_device,encoder,0);
        std::vector<unsigned> sizes;
        const auto before=prepared_vertex_draws[0];
        measure_world=true;captured_prepared_sizes=&sizes;
        for(const auto index:order)record(*objects[index],20,general,encoder,output,pass,bindings,uploads);
        const auto ok=pass.finish() && uploads.finish();
        measure_world=false;captured_prepared_sizes=nullptr;
        need(ok,"seal the ordered composition");
        if(!general) {
            unsigned vertices=0;for(const auto count:sizes)vertices+=count;
            need(vertices==12,"ordered composition preserves both objects and duplicate triangles");
        }
        return RosterResult{read_exact_planes(encoder,output),uploads.vertices.copy_bytes(),prepared_vertex_draws[0]-before};
    };
    constexpr std::array<std::array<unsigned,2>,8> orders{{{0,1},{1,0},{0,1},{1,0},{0,0},{0,0},{0,1},{1,0}}};
    for(const auto *object:objects)observe(*object);
    unsigned cold_calls=0;
    Pixels forward,reverse;
    for(unsigned i=0;i<orders.size();++i) {
        const auto actual=roster(orders[i],false),expected=roster(orders[i],true);
        need(same(actual.pixels,expected.pixels),"AB, BA and AA preserve the general Model exact planes");
        if(!i) {cold_calls=actual.calls;forward=actual.pixels;}
        if(i==1)reverse=actual.pixels;
        need(cold_calls==1 && actual.calls==cold_calls,"a reordered resident run keeps the cold composition's single draw");
        if(i>=5)need(actual.copied==0,"warmed forward, reverse and duplicate compositions reuse complete GPU ranges");
        std::printf("PREPARED_ORDER step=%u order=%u%u copied_bytes=%llu draws=%u\n",i,orders[i][0],orders[i][1],
            static_cast<unsigned long long>(actual.copied),actual.calls);
    }
    need(forward.color!=reverse.color,"reversing overlapping objects changes the visible image");
    // Renderer ownership returns to SDL after its worker has joined. Keep
    // row identity, GPU residency and the same bounded cache through that
    // serial handoff; no two threads touch the renderer concurrently.
    observe(*node);
    const auto before_handoff=verify(*node,400,"handoff-first").first;
    const auto worker=[&](unsigned phase,const char *label,std::uint64_t expected) {
        std::exception_ptr failure;
        std::optional<std::pair<Pixels,std::uint64_t>> result;
        std::thread([&] {
            try {result=verify(*node,phase,label);}
            catch(...) {failure=std::current_exception();}
        }).join();
        if(failure)std::rethrow_exception(failure);
        need(result && result->second==expected,"serial renderer handoff shares the retained row and GPU cache");
        return std::move(result->first);
    };
    need(worker(400,"handoff-worker-held",0)==before_handoff,
         "another recording thread observes the same retained pixels");
    worker(401,"handoff-worker-new",0);
    const auto returned=verify(*node,400,"handoff-returned");
    need(returned.second==0 && returned.first==before_handoff,
         "returning ownership preserves prior row identities and immutable page contents");

    // The complete recurring working set fits the row cache. Hash collisions
    // must not recreate identities and invalidate otherwise reusable GPU runs.
    // Keep geometry owners stable while cycling three sampled camera charts.
    constexpr unsigned cohort_size=128,cohort_phases=3;
    std::vector<std::shared_ptr<const WorldInstance>> cohort;
    cohort.reserve(cohort_size);
    for(unsigned i=0;i<cohort_size;++i) {
        auto member=item;
        member.source.instance=member.source.resource=0x505300u+i;
        member.source.frame=1;
        auto geometry=std::make_shared<scene_source::WorldGeometry>(*mesh);
        for(unsigned j=0;j<geometry->count;++j) {
            auto &local=geometry->vertices[j].local;
            local[0]+=float(i%16)*.0625f;
            local[1]+=float(i/16)*.125f;
            local[2]+=float(i)*.5f;
        }
        member.source.geometry=std::move(geometry);
        cohort.push_back(queue(member));
    }
    struct CohortResult {
        Pixels pixels;
        std::uint64_t copied,seals,sealed_bytes;
        unsigned calls;
    };
    const auto cycle=[&](unsigned phase,bool general) {
        const auto encoder=at1VkBeginEncoding(g_device);
        auto &output=general ? *reference : *target;
        clear(encoder,output);
        SceneRenderPass pass;SceneBindings bindings;VisualWorldUploads uploads(g_device,encoder,0);
        std::vector<unsigned> sizes;
        const auto before=vertex_work;
        const auto draws=prepared_vertex_draws[0];
        measure_world=true;captured_prepared_sizes=&sizes;
        for(const auto &member:cohort)
            record(*member,phase*16,general,encoder,output,pass,bindings,uploads);
        const auto ok=pass.finish() && uploads.finish();
        measure_world=false;captured_prepared_sizes=nullptr;
        need(ok,"seal the recurring camera cohort");
        if(!general) {
            unsigned vertices=0;for(const auto count:sizes)vertices+=count;
            need(vertices==cohort_size*6,"every recurring cohort mesh reaches the prepared raster path");
        }
        const auto work=vertex_work;
        return CohortResult{read_exact_planes(encoder,output),uploads.vertices.copy_bytes(),
            work.seals-before.seals,work.sealed_bytes-before.sealed_bytes,prepared_vertex_draws[0]-draws};
    };
    std::array<Pixels,cohort_phases> expected_cohort;
    for(unsigned phase=0;phase<cohort_phases;++phase)expected_cohort[phase]=cycle(phase,true).pixels;
    // The first complete source frame should only enter probation. The
    // next recording materializes it once for all subsequent camera poses.
    {
        const auto encoder=at1VkBeginEncoding(g_device);
        {
            VisualWorldUploads uploads(g_device,encoder,0);
            for(const auto &member:cohort)
                need(!prepare_rows(uploads,*member),"a new mesh is observed before preparing its rows");
            need(uploads.finish() && uploads.vertices.copy_bytes()==0,
                 "probation retains CPU recipes without publishing speculative GPU rows");
        }
        at1VkEncoderRelease(encoder);
    }
    unsigned cohort_calls=0;
    need(expected_cohort[0].color!=expected_cohort[1].color && expected_cohort[1].color!=expected_cohort[2].color,
         "the recurring camera charts actually change visible pixels");
    for(unsigned frame=0;frame<4*cohort_phases;++frame) {
        const auto phase=frame%cohort_phases;
        const auto before=prepared_world_vertices().usage();
        const auto actual=cycle(phase,false);
        need(same(actual.pixels,expected_cohort[phase]),"recurring cohort preserves general Model RGBA8/R32/D32");
        need(std::ranges::count(actual.pixels.color,background)<std::ptrdiff_t(width*height-16),
             "each recurring cohort phase shades visible pixels");
        const auto usage=prepared_world_vertices().usage();
        if(!frame) {
            cohort_calls=actual.calls;
            need(actual.copied==cohort_size*row_bytes,"cold cohort copies each prepared row once");
        } else {
            need(!actual.copied && !actual.seals && !actual.sealed_bytes,
                 "changing camera pose never copies or flushes prepared rows");
            need(usage.reused_bytes-before.reused_bytes==cohort_size*row_bytes && usage.cpu_bytes==before.cpu_bytes,
                 "a new pose reuses every resident row without a second CPU recipe");
        }
        need(cohort_calls && actual.calls==cohort_calls,"each camera pose preserves the cold run's draw count");
        need(usage.cpu_bytes+usage.resident_bytes+usage.run_bytes<=32ull<<20,
             "recurring CPU rows and complete GPU runs keep the existing memory budget");
        std::printf("PREPARED_CYCLE frame=%u phase=%u meshes=%u copied_bytes=%llu seals=%llu sealed_bytes=%llu draws=%u cpu_bytes=%llu resident_bytes=%llu run_bytes=%llu\n",
            frame,phase,cohort_size,static_cast<unsigned long long>(actual.copied),
            static_cast<unsigned long long>(actual.seals),static_cast<unsigned long long>(actual.sealed_bytes),actual.calls,
            static_cast<unsigned long long>(usage.cpu_bytes),static_cast<unsigned long long>(usage.resident_bytes),
            static_cast<unsigned long long>(usage.run_bytes));
    }
    // A repeated source walk longer than the old probation FIFO evicted
    // every observation just before reuse, even with ample row storage.
    std::array<std::uint64_t,1100> ids{};
    std::vector<std::unique_ptr<WorldInstance>> walk;
    for(unsigned i=0;i<ids.size();++i)walk.push_back(pressure_mesh(40000+i));
    for(unsigned frame=0;frame<3;++frame) {
        const auto encoder=at1VkBeginEncoding(g_device);
        {
            VisualWorldUploads uploads(g_device,encoder,0);
            for(unsigned i=0;i<ids.size();++i) {
                const auto input=prepare_rows(uploads,*walk[i]);
                need(bool(input)==bool(frame),"a complete repeated source admits every prepared instance");
                if(frame==1)ids[i]=input.rows->identity;
                if(frame==2)need(input.rows->identity==ids[i],"a warm source preserves every prepared row identity");
            }
            need(uploads.finish() && !uploads.vertices.copy_bytes(),"admission alone uploads no geometry");
        }
        at1VkEncoderRelease(encoder);
    }
    fence();
    hw::scene_reset(true);
    need(LV.world_vertex_pages.resident.empty() && LV.world_vertex_pages.resident_bytes==0,
         "scene reset releases all immutable prepared page owners");
    std::puts("PASS prepared vertex residency: exact pixels, ordered duplicate rows, reservation replacement, cancellation, flush retry, one-use controls, bounded pressure, retained revisions and recurring camera cohorts.");
    return 0;
} catch(const std::exception &error) {
    std::fprintf(stderr,"PREPARED_VERTEX_FAILURE %s\n",error.what());return 1;
}
