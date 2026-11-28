// Run each actual retail dispatcher route twice: original packets and the
// production source cut with an accepted native-render boundary. The allocator,
// HSE references and context writes still execute as retail AOT. The surface
// projector reuses only the exact inputs already compiled by the native owner.
static void plain_continuation_test(Resources &res,recipe::Source src,const char *artifacts) {
    using namespace ps2;
    namespace graph=at1_effect_graph_cut;
    constexpr unsigned effect=0x18000,actor=0x13000,gp=0x40000,sp=0x1000000;
    constexpr unsigned buffer=0x200000,capacity=0x80000,caller=0x1db8e8;
    constexpr unsigned shadow=0xc26520,page=gen::target>>5;
    constexpr unsigned page_counts=0xacd010,page_owner=0xacc810,arena_records=0xa7ca50;
    constexpr unsigned image=0xadf8a0,reference_page=80,stamps=0xc26120;
    assert(setenv("AT1_RENDER_TAIL_TRACE","17:17",1)==0);
    unsigned checked=0;
    for (unsigned variant=0;variant<4;++variant)
    for (const unsigned mode:{0u,6u,7u,1u,2u,8u,9u,10u,11u,13u,14u,15u,16u,33u,34u,35u}) {
        const bool direct=recipe::plain_mode(mode);
        Snapshot input;
        put(input.effect,20,mode);put(input.effect,24,mode==10 ? 2u : 0u);
        put(input.effect,44,std::int8_t{3});put(input.effect,256,std::uint64_t{0x517});
        put(input.effect,184,std::uint8_t{128});put(input.effect,185,std::uint8_t{92});
        put(input.effect,186,std::uint8_t{57});
        if (variant) put(input.actor,119,std::uint8_t{128});
        if (variant==3) put(input.actor,132,std::int16_t{327});
        src.hse_projection=recipe::Source::HseProjection{*src.projection,variant==2};
        src.inherited_scissor=src.scissor;
        std::memcpy(g_ram+effect,input.effect.data(),input.effect.size());
        std::memcpy(g_ram+actor,input.actor.data(),input.actor.size());
        std::memset(g_ram+shadow,0x55,120);std::memset(g_ram+buffer,0x7a,capacity);
        st32(shadow,128);st32(shadow+4,128);st32(shadow+8,1);
        st32(gen::queue,buffer);st32(gen::queue+48,0);st32(0xd01850,gen::queue);
        std::memcpy(g_ram+0xd01850+208,&*src.projection,sizeof(*src.projection));
        st32(0xd01850+1156,variant==2);
        st8(gp-26616,1);st8(gp-26615,0);
        st16(gp-26614,256);st16(gp-26612,256);st8(gp-26610,8);st8(gp-26609,8);
        st16(gp-26608,1);st16(gp-26606,31);st16(gp-26604,19);st16(gp-26602,610);st16(gp-26600,411);
        st32(gen::arena_head-4,0x100000);st32(gen::arena_head+4,page*2048);st32(gen::arena_head+8,0);
        st32(gen::arena_head+12,0);st32(gen::arena_head+16,gen::arena_head);
        st32(gp-17204,0);st32(gp-17208,page);st32(gp-17192,gen::target);
        st16(page_counts+2*page,0);st32(page_owner+4*page,0x1234);st32(arena_records+4*page,0);
        st32(image,reference_page*32);st16(image+26,64);st16(image+16,0);
        st32(gp-17172,35);st16(stamps+2*reference_page,0);st16(stamps+2*(reference_page+1),0);
        Cpu entry{};entry.budget=1000000;
        std::memcpy(entry.vu0.vf+20,&*src.projection,sizeof(*src.projection));
        entry.vu0.vf[0].w[3]=std::bit_cast<std::uint32_t>(1.f);entry.vu0.status=0x620;
        set32(entry.r[4],effect);set32(entry.r[16],effect);set32(entry.r[28],gp);
        set32(entry.r[29],sp);set32(entry.r[31],caller);
        recipe::ProjectionBatch projection;
        const auto group=direct ? recipe::compile_plain(*recipe::read_plain(input.effect,input.actor),src,&projection) :
            recipe::compile_layered(*recipe::read_layered(input.effect,input.actor),src,&projection);
        assert(group && !group->passes.empty());
        assert(projection.waves.empty() && projection.retained_strips==projection.surfaces.size());
        const unsigned allocations=group->surfaces.size()-1;
        const bool has_direct=std::ranges::any_of(group->passes,[](const auto &pass) {
            return std::holds_alternative<model::ImageQuad>(pass);
        });
        const auto before=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
        const auto reset=[&] {
            std::memcpy(g_ram,before.data(),before.size());graph::cancel();
            gen::heap_live=false;gen::heap_allocations=gen::heap_releases=0;
            gen::fixture_staged=gen::fixture_yield_projected=false;
            gen::fixture_yield_hse=false;
            gen::fixture_projection={};gen::fixture_projection_proof={};gen::fixture_trace_frame=17;
        };
        reset();auto original=entry;gen::unit_001F(original,183,0);
        assert(original.pc==caller && original.r[29].w[0]==sp);
        assert(!gen::heap_live && gen::heap_allocations==allocations);
        assert(gen::heap_allocations==gen::heap_releases);
        const unsigned end=ld32(gen::queue);assert(end>buffer && end<=buffer+capacity);
        const auto after=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
        const auto stem=std::string(artifacts)+"/plain-"+std::to_string(mode)+"-"+std::to_string(variant);
        const auto write=[&](const char *suffix,const std::uint8_t *bytes) {
            std::ofstream file(stem+suffix,std::ios::binary);
            assert(file.write(reinterpret_cast<const char*>(bytes+buffer),end-buffer));
        };
        write("-original.gif.bin",after.data());
        reset();auto cut=entry;gen::fixture_staged=true;gen::fixture_projection=projection;
        gen::unit_001F(cut,183,0);gen::fixture_staged=false;
        const auto equal_state=[&](const Cpu &actual) {
            assert(actual.pc==original.pc && actual.budget==original.budget);
            assert(std::memcmp(actual.r,original.r,sizeof actual.r)==0);
            assert(std::memcmp(actual.f,original.f,sizeof actual.f)==0);
            assert(std::memcmp(&actual.vu0,&original.vu0,sizeof actual.vu0)==0);
            assert(std::memcmp(&actual.hi,&original.hi,sizeof actual.hi)==0);
            assert(std::memcmp(&actual.lo,&original.lo,sizeof actual.lo)==0);
            assert(actual.fcr31==original.fcr31 && actual.facc==original.facc && actual.sa==original.sa);
            assert(!gen::heap_live && gen::heap_allocations==allocations);
            assert(gen::heap_allocations==gen::heap_releases && ld32(gen::queue)==end);
            assert(std::memcmp(g_ram,after.data(),buffer)==0);
            assert(std::memcmp(g_ram+end,after.data()+end,kRamSize-end)==0);
            assert(!graph::pending());
        };
        equal_state(cut);assert(std::memcmp(g_ram+buffer,after.data()+buffer,end-buffer)!=0);
        assert(gen::fixture_projection_proof.projected_vertices==2*projection.retained_strips);
        assert(!gen::fixture_projection_proof.projection_misses);
        const auto native_packets=std::vector<std::uint8_t>(g_ram+buffer,g_ram+end);
        write("-cut.gif.bin",g_ram);

        // Check both a plain source and a layered source whose direct HSE
        // changes the active matrix. Refused cached inputs must execute the
        // original arithmetic with identical final CPU/RAM and packet bytes.
        if ((mode==0 && variant==0) || (mode==1 && variant==1)) for (unsigned mismatch=0;mismatch<2;++mismatch) {
            reset();auto refused_projection=entry;gen::fixture_staged=true;gen::fixture_projection=projection;
            for (auto &surface:gen::fixture_projection.surfaces) {
                if (!mismatch) surface.matrix[0][0]+=1.f;
                else for (auto &lane:surface.corners) ++lane.local[0];
            }
            gen::unit_001F(refused_projection,183,0);gen::fixture_staged=false;
            equal_state(refused_projection);
            assert(std::memcmp(g_ram+buffer,native_packets.data(),native_packets.size())==0);
            assert(!gen::fixture_projection_proof.projected_vertices);
            assert(gen::fixture_projection_proof.projection_misses==2*projection.retained_strips);
        }

        // Unwind after the native receipt but before the first composite
        // packet, then resume through real generated entry tables.
        reset();auto yielded=entry;gen::fixture_staged=true;
        gen::fixture_projection=projection;
        gen::fixture_yield_hse=has_direct;gen::fixture_yield_projected=!has_direct;
        gen::unit_001F(yielded,183,0);gen::fixture_staged=false;
        const auto yield_pc=has_direct ? (variant==3 ? 0x1284f8u : variant==2 ? 0x127e40u : 0x128144u) : 0x158040u;
        assert(!gen::fixture_yield_projected && !gen::fixture_yield_hse && yielded.pc==(yield_pc|kUnwind) && graph::pending());
        unsigned resumes=0;
        while (yielded.pc!=caller) {
            assert(++resumes<20);graph::after_dispatch(yielded,1,false);
            yielded.pc&=~kUnwind;graph::before_dispatch(yielded,1,false);
            const unsigned pc=yielded.pc;
            if (pc>=0x124000 && pc<0x128000) gen::unit_0009(yielded,gen::entries_0009[(pc-0x124000)/4],0);
            else if (pc>=0x128000 && pc<0x12c000) gen::unit_000A(yielded,gen::entries_000A[(pc-0x128000)/4],0);
            else if (pc>=0x158000 && pc<0x15c000) gen::unit_0016(yielded,gen::entries_0016[(pc-0x158000)/4],0);
            else if (pc>=0x178000 && pc<0x17c000) gen::unit_001E(yielded,gen::entries_001E[(pc-0x178000)/4],0);
            else if (pc>=0x17c000 && pc<0x180000) gen::unit_001F(yielded,gen::entries_001F[(pc-0x17c000)/4],0);
            else { std::fprintf(stderr,"unexpected plain continuation %08x\n",pc);std::abort(); }
        }
        equal_state(yielded);
        assert(gen::fixture_projection_proof.projected_vertices==2*projection.retained_strips);
        assert(!gen::fixture_projection_proof.projection_misses);
        assert(std::memcmp(g_ram+buffer,native_packets.data(),native_packets.size())==0);
        // No receipt means the exact old packet stream, not a lost effect.
        reset();auto refused=entry;gen::unit_001F(refused,183,0);equal_state(refused);
        assert(std::memcmp(g_ram+buffer,after.data()+buffer,end-buffer)==0);
        ++checked;
    }
    (void)res;
    std::printf("plain/layered source retirement: %u routes, identical guest state, synchronous/resumed packets equal\n",checked);
}
