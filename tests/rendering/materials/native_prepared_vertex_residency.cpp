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

    // A cold B reservation overwrites the writable page from cold A. A's
    // CPU cache hit must not read B through a stale same-address receipt.
    need(verify(*node,1,"cycle-a-first").second==0,"a new chart stays on the resident GPU route");
    need(verify(*node,1,"cycle-a-recurring").second==row_bytes,"recurring chart has new prepared rows");
    need(verify(*node,2,"cycle-b-first").second==0,"another new chart stays on the resident GPU route");
    need(verify(*node,2,"cycle-b-recurring").second==row_bytes,"another recurring chart fills the writable page");
    need(verify(*node,1,"cycle-a-return").second==row_bytes,"a replaced reservation is rebuilt and promoted");
    need(verify(*node,1,"cycle-a-held").second==0,"the repeated chart now owns its GPU representation");
    const auto before_duplicate=prepared_world_vertices().usage().promotions;
    need(verify(*node,3,"same-encoder-duplicate",2).second==0,
         "same-encoder duplicates do not admit speculative CPU preparation");
    need(verify(*node,3,"recurring-duplicate",2).second==2*row_bytes,
         "a duplicate object remains twice in one contiguous ordered run");
    need(prepared_world_vertices().usage().promotions==before_duplicate,
         "duplicate rows in a new run do not prove cross-recording recurrence");

    // These known opaque, full-image indexed materials are filtered by the
    // production recorder. The ownership oracle must prepare the exact same
    // descriptor and AF bit: otherwise its cancelled recording and the
    // subsequent production draw exercise different CPU row keys.
    const auto prepare_rows=[&](VisualWorldUploads &uploads,const WorldInstance &value,const WorldModelUniform &view) {
        const auto &material=*value.material;
        const bool filtered=native_texture_decoder.mip_filtering();
        need(filtered ? bool(material.mip_buffer) : bool(material.buffer),
             "production has published the fixture's selected material variant");
        return uploads.prepare_vertices(value,view.camera,view,
            filtered ? material.mip_words : material.setup_words,material.setup.data(),false,filtered);
    };
    const auto observe=[&](const WorldInstance &value,unsigned phase) {
        const auto encoder=at1VkBeginEncoding(g_device);
        {
            VisualWorldUploads uploads(g_device,encoder,0);
            const auto view=program(phase);
            (void)prepare_rows(uploads,value,view);
        }
        at1VkEncoderRelease(encoder);
    };
    const auto prepare=[&](unsigned phase,bool seal,bool repeated,bool fail=false,bool admit=true) {
        if(admit)observe(*node,phase);
        const auto encoder=at1VkBeginEncoding(g_device);
        {
            VisualWorldUploads uploads(g_device,encoder,0);
            const auto view=program(phase);
            const auto before=vertex_work;
            const auto rows=prepare_rows(uploads,*node,view);
            need(vertex_work.allocations==before.allocations && vertex_work.seals==before.seals &&
                 uploads.vertices.copy_bytes()==0,"a CPU row lease does not allocate, copy or publish a GPU page");
            if(!admit) {
                need(!rows && !prepare_rows(uploads,*node,view),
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
    prepare(4,false,false);
    need(verify(*node,4,"cancelled-unsealed").second==row_bytes,"cancelled unsealed bytes cannot supply a different encoder");
    prepare(5,true,true);
    need(verify(*node,5,"cancelled-sealed").second==0,"sealed host-written inputs survive encoder cancellation");
    prepare(6,true,true,true);
    need(verify(*node,6,"seal-failure-retry").second==row_bytes,"a refused flush leaves no published cross-encoder receipt");

    const auto before_moving=prepared_world_vertices().usage();
    const auto moving_allocations=vertex_work.allocations;
    for(unsigned i=0;i<12;++i)prepare(200+i,true,true,false,false);
    const auto after_moving=prepared_world_vertices().usage();
    need(after_moving.promotions==before_moving.promotions &&
         after_moving.resident_pages==before_moving.resident_pages,
         "same-encoder-only recurrence at moving camera times does not retain pages");
    need(vertex_work.allocations==moving_allocations && after_moving.cpu_bytes==before_moving.cpu_bytes,
         "moving duplicate runs allocate neither expanded CPU rows nor upload pages");

    // Different source banks may each own a World recorder while sharing
    // one native encoder. They are one observation for retention admission.
    const auto before_banks=prepared_world_vertices().usage();
    const auto bank_allocations=vertex_work.allocations;
    std::vector<std::uint64_t> encoder_ids;
    for(unsigned phase=300;phase<312;++phase) {
        const auto encoder=at1VkBeginEncoding(g_device);
        const auto identity=at1VkEncoderGetRecordingId(encoder);
        need(identity && std::ranges::find(encoder_ids,identity)==encoder_ids.end(),
             "native recording identity survives cancellation and recycled handle addresses");
        encoder_ids.push_back(identity);
        for(unsigned bank=0;bank<2;++bank) {
            VisualWorldUploads uploads(g_device,encoder,0);
            need(uploads.vertices.recording()==identity,"both bank owners use the native encoder identity");
            const auto view=program(phase);
            const auto rows=prepare_rows(uploads,*node,view);
            need(!rows && uploads.finish() && uploads.vertices.copy_bytes()==0,
                 "same-encoder bank repetition does not prepare a one-use chart");
        }
        at1VkEncoderRelease(encoder);
    }
    const auto after_banks=prepared_world_vertices().usage();
    need(after_banks.promotions==before_banks.promotions && after_banks.resident_pages==before_banks.resident_pages &&
         vertex_work.allocations==bank_allocations && after_banks.cpu_bytes==before_banks.cpu_bytes,
         "same-encoder bank recurrence does not retain one-use moving pages");
    std::printf("PREPARED_BANKS encoders=%zu banks_per_encoder=2 promotions=%llu allocations=%llu\n",encoder_ids.size(),
        static_cast<unsigned long long>(after_banks.promotions-before_banks.promotions),
        static_cast<unsigned long long>(vertex_work.allocations-bank_allocations));

    // Keep a queued draw and then an encoded draw alive while cache pressure
    // retires their page owner. The World pass and native encoder must retain
    // that exact buffer independently through their later fence/readback.
    const auto pressure=[&](unsigned start) {
        for(unsigned i=0;i<18;++i) {
            prepare(start+i,true,false);
            prepare(start+i,true,false); // a different recording proves recurrence
        }
        const auto usage=prepared_world_vertices().usage();
        need(usage.cpu_bytes+usage.resident_bytes+usage.run_bytes<=32ull<<20,"page pressure remains within the actual allocation budget");
    };
    for(unsigned stage=0;stage<2;++stage) {
        const unsigned phase=80+stage;
        observe(*node,phase);
        verify(*node,phase,"reader-first");
        need(verify(*node,phase,"reader-held").second==0,"reader has a resident immutable page");
        const auto &pages=LV.world_vertex_pages.resident;
        const auto newest=std::ranges::max_element(pages,{},&WorldVertexPages::Resident::used);
        const auto observed=newest->generation;
        const auto encoder=at1VkBeginEncoding(g_device);
        clear(encoder,*target);
        SceneRenderPass pass;SceneBindings bindings;VisualWorldUploads uploads(g_device,encoder,0);
        const auto view=program(phase);
        const auto lease=prepare_rows(uploads,*node,view);
        record(*node,phase,false,encoder,*target,pass,bindings,uploads);
        if(stage)need(pass.finish() && uploads.finish(),"publish native commands before cache retirement");
        const auto live_owners=stage ? 1l : 2l; // this observer and, before flush, pending_
        need(lease.rows.use_count()==live_owners+1,"CPU cache and live readers own the exact row lease");
        unsigned probes=0;
        {
            VisualWorldUploads cpu_pressure(g_device,encoder,0);
            while(lease.rows.use_count()>live_owners && probes<16384) {
                const auto next=program(1000+probes++);
                observe(*node,1000+probes-1);
                need(bool(prepare_rows(cpu_pressure,*node,next)),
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
        need(same(actual,paint(*node,phase,true).first),"retired prepared page survives queued/native commands and fence");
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
    for(const auto *object:objects)observe(*object,20);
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
    observe(*node,400);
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
    std::array<unsigned,cohort_phases> cohort_calls{};
    for(unsigned phase=0;phase<cohort_phases;++phase)expected_cohort[phase]=cycle(phase,true).pixels;
    // Observe complete source frames before the camera returns. Adjacent
    // per-mesh duplicates hide probation collisions between other meshes and
    // phases, even when the complete recurring working set fits the cache.
    for(unsigned observation=0;observation<2;++observation)
        for(unsigned phase=0;phase<cohort_phases;++phase) {
            const auto encoder=at1VkBeginEncoding(g_device);
            {
                VisualWorldUploads uploads(g_device,encoder,0);
                const auto view=program(phase*16);
                for(const auto &member:cohort) {
                    const auto rows=prepare_rows(uploads,*member,view);
                    need(bool(rows)==bool(observation),
                         "every mesh in a recurring source frame is admitted on its second camera observation");
                }
                need(uploads.finish() && uploads.vertices.copy_bytes()==0,
                     "probation retains CPU recipes without publishing speculative GPU rows");
            }
            at1VkEncoderRelease(encoder);
        }
    need(expected_cohort[0].color!=expected_cohort[1].color && expected_cohort[1].color!=expected_cohort[2].color,
         "the recurring camera charts actually change visible pixels");
    for(unsigned frame=0;frame<4*cohort_phases;++frame) {
        const auto phase=frame%cohort_phases;
        const auto actual=cycle(phase,false);
        need(same(actual.pixels,expected_cohort[phase]),"recurring cohort preserves general Model RGBA8/R32/D32");
        need(std::ranges::count(actual.pixels.color,background)<std::ptrdiff_t(width*height-16),
             "each recurring cohort phase shades visible pixels");
        if(frame<cohort_phases) {
            cohort_calls[phase]=actual.calls;
            need(actual.copied==cohort_size*row_bytes,"cold cohort copies each prepared row once");
        }
        need(actual.calls==cohort_calls[phase],"cross-phase residency preserves each cold run's draw count");
        if(frame>=2*cohort_phases)
            need(!actual.copied && !actual.seals && !actual.sealed_bytes,
                 "the warm recurring working set needs no prepared row copy or host flush");
        const auto usage=prepared_world_vertices().usage();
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
    for(unsigned frame=0;frame<3;++frame) {
        const auto encoder=at1VkBeginEncoding(g_device);
        {
            VisualWorldUploads uploads(g_device,encoder,0);
            for(unsigned i=0;i<ids.size();++i) {
                auto view=program(0);
                view.camera[3][0]=float(2*i+1)/2048.f;
                const auto input=prepare_rows(uploads,*node,view);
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
    std::puts("PASS prepared vertex residency: exact pixels, ordered duplicate rows, reservation replacement, cancellation, flush retry, moving controls, bounded pressure, retained revisions and recurring camera cohorts.");
    return 0;
} catch(const std::exception &error) {
    std::fprintf(stderr,"PREPARED_VERTEX_FAILURE %s\n",error.what());return 1;
}
